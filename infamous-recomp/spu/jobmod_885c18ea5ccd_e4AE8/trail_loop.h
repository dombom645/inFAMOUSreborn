/* local: the spark-trail loop of jobmod_885c18ea5ccd (w0), written by hand. native.h hooks it at 0x64E0.
 *
 * One call handles one emitter E: every 32-byte particle of the pool is kept (packed to the front) or dropped, checked against up to a few planes it may
 * bounce off, and drawn as a trail: N + 1 points along its path from now back to `length` seconds ago, 28 bytes each. The box around all of it is kept.
 *
 *   particle: 0 start xyz (f32)  12 velocity xyz (f32)  24 birth tick (i32)  28 dies at this age (f16)  30 colour (u8)
 *   point:    0 pos xyz  12 width (f32)  16 direction xyz (f16)  22 how far back (f16)  24 rgba (u8)
 *   E: 0x70.7C texture fade  7D height fade  A0 four planes of the view  110 camera  120 tick  1D0 colours  1E0 width polynomial  200 trail length
 *      204 N  205 colours used  206 one colour per particle  240 planes to bounce off  260 how many  270 particles  294 gravity
 *
 * Bit-identical to the lifted loop: same order of operations, one SPU op per float op (d466_loop.h says how). A particle that meets a plane goes through
 * the lifted 0x56C0 (it may add particles to the pool). Not handled (returns 0): the texture fade, more than 4 points. */
#pragma once
#include "../jobmod_d46637430ef9_e5BB8/d466_loop.h"
void jobmod_885c18ea5ccd_e4AE8_rc_spu_func_000056C0(spu_context* ctx);

#ifndef TR885_COUNT
#define TR885_COUNT   /* trail_fuzz.c counts */
#endif
#define TR_SPL(v, i) _mm_shuffle_ps(v, v, (i) * 0x55)
D4_INL __m128 tr_sum(__m128 x, __m128 y, __m128 z) { return _mm_add_ps(_mm_add_ps(x, y), z); }
D4_INL __m128 tr_rsqrt4(__m128 q)
{
    const u128 a = spu__fst(q); const __m128 e = d4_finq(spu__vi(spu_fi(a, spu_frsqest(a))));
    return _mm_fmadd_ps(_mm_fnmadd_ps(q, _mm_mul_ps(e, e), _mm_set1_ps(1.0f)), _mm_mul_ps(e, _mm_set1_ps(0.5f)), e);
}
D4_INL __m128i tr_f2h4(__m128 f)   /* halves, in the low 16 bits of each lane */
{
    const __m128i b = _mm_castps_si128(f), ex = _mm_and_si128(_mm_srli_epi32(b, 13), _mm_set1_epi32(0xFF << 10));
    __m128i e = _mm_min_epi32(_mm_max_epi32(_mm_sub_epi32(ex, _mm_set1_epi32(112 << 10)), _mm_set1_epi32(0x400)), _mm_set1_epi32(0x7C00));
    e = _mm_andnot_si128(_mm_cmpeq_epi32(ex, _mm_setzero_si128()), e);
    return _mm_or_si128(_mm_or_si128(e, _mm_and_si128(_mm_srli_epi32(b, 16), _mm_set1_epi32(0x8000))), _mm_and_si128(_mm_srli_epi32(b, 13), _mm_set1_epi32(0x3FF)));
}
/* colours at u (0 = now) along K colours: lanes = the points' words, bytes in memory order */
D4_INL __m128i tr_colours(const uint8_t* ls, uint32_t tab, __m128 u, int32_t K)
{
    const __m128 x = _mm_mul_ps(u, _mm_set1_ps(d4_flt(K)));
    const __m128i t = _mm_cvttps_epi32(_mm_min_ps(x, _mm_set1_ps(2147483520.0f))), top = _mm_set1_epi32(K - 1); const __m128 tf = _mm_cvtepi32_ps(t), sm = _mm_cmplt_ps(_mm_andnot_ps(_mm_set1_ps(-0.0f), x), _mm_set1_ps(8388608.0f));
    const __m128i i0 = _mm_min_epi32(_mm_add_epi32(t, _mm_castps_si128(_mm_and_ps(sm, _mm_cmpgt_ps(tf, x)))), top), i1 = _mm_min_epi32(_mm_sub_epi32(t, _mm_castps_si128(_mm_and_ps(sm, _mm_cmpgt_ps(x, tf)))), top);
    const __m128 f = _mm_sub_ps(x, _mm_cvtepi32_ps(i0)), g = _mm_sub_ps(_mm_set1_ps(1.0f), f);
    int32_t a[4], b[4], ca[4], cb[4]; _mm_storeu_si128((__m128i*)a, i0); _mm_storeu_si128((__m128i*)b, i1);
    for (int k = 0; k < 4; k++) { memcpy(&ca[k], ls + ((tab + 4u * (uint32_t)a[k]) & SPU_LS_MASK), 4); memcpy(&cb[k], ls + ((tab + 4u * (uint32_t)b[k]) & SPU_LS_MASK), 4); }
    const __m128i wa = _mm_loadu_si128((const __m128i*)ca), wb = _mm_loadu_si128((const __m128i*)cb); __m128i r[2];
    if (_mm_movemask_epi8(_mm_cmpeq_epi32(wa, wb)) == 0xFFFF) return wa;
    for (int k = 0; k < 2; k++) {   /* two points at a time; always up from the smaller byte */
        const __m256i ia = _mm256_cvtepu8_epi32(k ? _mm_srli_si128(wa, 8) : wa), ib = _mm256_cvtepu8_epi32(k ? _mm_srli_si128(wb, 8) : wb);
        const __m256 A = _mm256_cvtepi32_ps(ia), B = _mm256_cvtepi32_ps(ib), e = _mm256_set1_ps(d4_f(0x3F7FBE76u));
        const __m128 fl = k ? _mm_unpackhi_ps(f, f) : _mm_unpacklo_ps(f, f), gl = k ? _mm_unpackhi_ps(g, g) : _mm_unpacklo_ps(g, g);
        const __m256 F = _mm256_set_m128(_mm_movehl_ps(fl, fl), _mm_movelh_ps(fl, fl)), G = _mm256_set_m128(_mm_movehl_ps(gl, gl), _mm_movelh_ps(gl, gl));
        const __m256i up = _mm256_add_epi32(ia, _mm256_cvttps_epi32(_mm256_mul_ps(F, _mm256_sub_ps(_mm256_add_ps(B, e), A))));
        const __m256i dn = _mm256_add_epi32(ib, _mm256_cvttps_epi32(_mm256_mul_ps(G, _mm256_sub_ps(_mm256_add_ps(A, e), B))));
        __m256i v = _mm256_blendv_epi8(dn, up, _mm256_cmpgt_epi32(ib, ia)); v = _mm256_blendv_epi8(v, ia, _mm256_cmpeq_epi32(ia, ib));
        v = _mm256_shuffle_epi8(v, _mm256_setr_epi8(0,4,8,12, -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1, 0,4,8,12, -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1));
        r[k] = _mm_unpacklo_epi32(_mm256_castsi256_si128(v), _mm256_extracti128_si256(v, 1));
    }
    return _mm_unpacklo_epi64(r[0], r[1]);
}
/* the lifted 0x56C0 for one particle that met a plane: its head age at sp + D0 */
static __attribute__((noinline)) void tr_bounce(spu_context* ctx, uint32_t sp, uint32_t ea, uint32_t pool, uint32_t q)
{
    TR885_COUNT const uint32_t v[5] = { sp, ea, pool, q, sp + 0xD0 }; static const uint8_t r[5] = { 1, 3, 4, 5, 6 };
    for (int i = 0; i < 5; i++) ctx->gpr[r[i]] = spu__vo(i == 0 ? spu__vi(ctx->gpr[1]) : _mm_set1_epi32((int)v[i]));
    ctx->gpr[0] = spu_link(0x6F30); const int32_t si = (int32_t)ctx->image_id; ctx->host_depth++;
    jobmod_885c18ea5ccd_e4AE8_rc_spu_func_000056C0(ctx); spu_drain_call(ctx, 0x6F30); ctx->host_depth--; spu_img_restore(ctx, si);
}

static int trail_particles(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls; u128* const g = ctx->gpr;
    const uint32_t sp = g[1]._u32[0], ea = g[82]._u32[0], pool = g[97]._u32[0], verts = g[125]._u32[0], npt = g[93]._u32[0], cnt0 = d4_r32(ls + ((ea + 0x270) & SPU_LS_MASK));
    if (((sp | ea | pool | verts) & 15) || npt - 2 > 2 || cnt0 - 1 >= 384 || sp < 0x800 || sp >= SPU_LS_SIZE - 0x4C0 || ea >= SPU_LS_SIZE - 0x400 || pool >= SPU_LS_SIZE - 384 * 32 || verts >= SPU_LS_SIZE) return 0;
    uint8_t* const E = ls + ea; if (E[0x7C]) return 0;
    const uint32_t nplane = E[0x260]; if (verts + (nplane ? 384u : cnt0) * npt * 28 > SPU_LS_SIZE) return 0;

    const __m128 one = _mm_set1_ps(1.0f), half = _mm_set1_ps(0.5f), G = d4_finq(spu__vi(g[94])), Gx = TR_SPL(G, 0), Gy = TR_SPL(G, 1), Gz = TR_SPL(G, 2);
    const __m128 Gb = _mm_setr_ps(d4_rf(E + 0x294), d4_rf(E + 0x298), d4_rf(E + 0x29C), 0);
    const __m128 back = _mm_castsi128_ps(spu__vi(g[120])), bx = TR_SPL(back, 0), by = TR_SPL(back, 1), bz = TR_SPL(back, 2);
    const float len = d4_rf(E + 0x200), ilen = d4_rcp(len), in = d4_rcp(d4_flt((int32_t)npt - 1)), far = d4_fin(g[117]._u32[0]), ifar = d4_fin(g[118]._u32[0]);
    const __m128 w0 = _mm_set1_ps(d4_rf(E + 0x1E0)), w1 = _mm_set1_ps(d4_rf(E + 0x1E4)), w2 = _mm_set1_ps(d4_rf(E + 0x1E8)), cam = d4_finq(d4_rq(E + 0x110));
    const __m128 lo0 = d4_finq(d4_rq(ls + 0x91C0)), hi0 = d4_finq(d4_rq(ls + 0x91B0));
    __m128 px = d4_finq(d4_rq(E + 0xA0)), py = d4_finq(d4_rq(E + 0xB0)), pz = d4_finq(d4_rq(E + 0xC0)), pw = d4_finq(d4_rq(E + 0xD0)); _MM_TRANSPOSE4_PS(px, py, pz, pw);
    const int32_t now = (int32_t)d4_r32(E + 0x120), K = E[0x205]; const int own = E[0x206] != 0, hfade = E[0x7D] != 0;
    __m128 bmin = _mm_castsi128_ps(spu__vi(g[98])), bmax = _mm_castsi128_ps(spu__vi(g[99])); uint32_t n = 0, nv = 0;

    for (uint32_t i = 0; i < d4_r32(E + 0x270); i++) {
        const uint8_t* const P = ls + ((pool + i * 32) & SPU_LS_MASK);
        const float age = d4_mul(d4_flt(now - (int32_t)d4_r32(P + 24)), d4_f(0x3A360B60u)), dies = d4_h2f(d4_r16(P + 28)); const int live = dies > age;
        if (!live && !(d4_sub(d4_add(dies, len), age) > 0.0f)) continue;   /* its trail has caught up */
        const uint32_t qa = pool + n++ * 32; uint8_t* const Q = ls + qa;
        const __m128i q0 = _mm_loadu_si128((const __m128i*)P), q1 = _mm_loadu_si128((const __m128i*)(P + 16)); _mm_storeu_si128((__m128i*)Q, q0); _mm_storeu_si128((__m128i*)(Q + 16), q1);
        if (0.0f > age) continue;
        const __m128 a = d4_finq(_mm_shuffle_epi8(q0, D4_BSWAP)), b = d4_finq(_mm_shuffle_epi8(q1, D4_BSWAP));
        const __m128 x0 = TR_SPL(a, 0), y0 = TR_SPL(a, 1), z0 = TR_SPL(a, 2); __m128 vx = TR_SPL(a, 3), vy = TR_SPL(b, 0), vz = TR_SPL(b, 1);
        float head = age;
        if (!live) head = dies;
        else if (nplane) {
            const __m128 T = _mm_set1_ps(age), v = _mm_shuffle_ps(_mm_unpacklo_ps(vx, vy), vz, _MM_SHUFFLE(0, 0, 1, 0)), gt = _mm_mul_ps(Gb, T);
            const __m128 vt = _mm_add_ps(v, gt), at = _mm_fmadd_ps(_mm_fmadd_ps(gt, half, v), T, a);
            for (uint32_t k = 0; k < nplane; k++) {
                const __m128 L = d4_finq(d4_rq(ls + ((ea + 0x240 + 16 * k) & SPU_LS_MASK)));
                if (d4_dot3(_mm_mul_ps(L, vt)) > 0.0f || !(0.0f > d4_sub(d4_dot3(_mm_mul_ps(L, at)), _mm_cvtss_f32(TR_SPL(L, 3))))) continue;
                const __m128i t = _mm_set1_epi32((int)__builtin_bswap32(d4_u(age))); _mm_storeu_si128((__m128i*)(ls + sp + 0xD0), t);
                tr_bounce(ctx, sp, ea, pool, qa); head = d4_rf(ls + sp + 0xD0); break;
            }
        }
        /* the points, newest last in t: t = age at the point, u = how far back of the trail's length */
        const float tail = d4_sub(age, len), t0 = tail > 0.0f ? tail : 0.0f, dt = d4_mul(in, d4_sub(head, t0)), du = d4_mul(ilen, dt), u0 = d4_mul(ilen, d4_sub(age, t0));
        const float t1 = d4_add(t0, dt), t2 = d4_add(t1, dt), t3 = d4_add(t2, dt), u1 = d4_sub(u0, du), u2 = d4_sub(u1, du), u3 = d4_sub(u2, du);
        const __m128 t = _mm_setr_ps(t0, t1, t2, t3), u = _mm_setr_ps(u0, u1, u2, u3);
        const __m128 gx = _mm_mul_ps(Gx, t), gy = _mm_mul_ps(Gy, t), gz = _mm_mul_ps(Gz, t);
        const __m128 dx = _mm_add_ps(vx, gx), dy = _mm_add_ps(vy, gy), dz = _mm_add_ps(vz, gz);
        __m128 X = _mm_fmadd_ps(_mm_fmadd_ps(gx, half, vx), t, x0), Y = _mm_fmadd_ps(_mm_fmadd_ps(gy, half, vy), t, y0), Z = _mm_fmadd_ps(_mm_fmadd_ps(gz, half, vz), t, z0);
        __m128 W = tr_sum(w0, _mm_mul_ps(u, w1), _mm_mul_ps(_mm_mul_ps(u, u), w2));   /* the constant term is 1 * w0 */
        __m128 p[4] = { X, Y, Z, W }; _MM_TRANSPOSE4_PS(p[0], p[1], p[2], p[3]);
        __m128 lo = lo0, hi = hi0;
        for (uint32_t k = 0; k < npt; k++) { const __m128 w = TR_SPL(p[k], 3); hi = _mm_max_ps(hi, _mm_add_ps(p[k], w)); lo = _mm_min_ps(lo, _mm_sub_ps(p[k], w)); }
        /* wholly outside one of the view's planes */
        const __m128 ex = _mm_max_ps(_mm_mul_ps(px, TR_SPL(lo, 0)), _mm_mul_ps(px, TR_SPL(hi, 0))), ey = _mm_max_ps(_mm_mul_ps(py, TR_SPL(lo, 1)), _mm_mul_ps(py, TR_SPL(hi, 1)));
        const __m128 ez = _mm_max_ps(_mm_mul_ps(pz, TR_SPL(lo, 2)), _mm_mul_ps(pz, TR_SPL(hi, 2)));
        if (_mm_movemask_ps(_mm_cmpgt_ps(_mm_setzero_ps(), _mm_sub_ps(tr_sum(ex, ey, ez), pw)))) continue;
        const __m128 mid = _mm_mul_ps(_mm_add_ps(lo, hi), half);
        float fade = d4_clamp01(d4_mul(d4_sub(far, d4_length(_mm_sub_ps(cam, mid))), ifar));
        if (__builtin_expect(hfade, 0)) fade = d4_mul(fade, d4_sub(1.0f, d4_height_fade(E, _mm_sub_ps(mid, cam))));
        if (d4_f(0x3B808080u) > fade) continue;
        bmax = _mm_max_ps(d4_finq(_mm_castps_si128(bmax)), hi); bmin = _mm_min_ps(lo, d4_finq(_mm_castps_si128(bmin)));

        const __m128 dd = tr_sum(_mm_mul_ps(dx, dx), _mm_mul_ps(dy, dy), _mm_mul_ps(dz, dz)), rs = tr_rsqrt4(dd), far0 = _mm_cmpgt_ps(dd, _mm_set1_ps(d4_f(0x0DA2425Fu)));
        const __m128i hx = tr_f2h4(_mm_blendv_ps(bx, _mm_mul_ps(dx, rs), far0)), hy = tr_f2h4(_mm_blendv_ps(by, _mm_mul_ps(dy, rs), far0)), hz = tr_f2h4(_mm_blendv_ps(bz, _mm_mul_ps(dz, rs), far0));
        const float s0 = d4_sub(1.0f, u0), s1 = d4_add(s0, du), s2 = d4_add(s1, du), s3 = d4_add(s2, du); const __m128i hu = tr_f2h4(_mm_setr_ps(s0, s1, s2, s3));
        __m128i col; if (own) { int32_t c; memcpy(&c, E + 0x1D0 + 4 * Q[30], 4); col = _mm_set1_epi32(c); } else col = tr_colours(ls, ea + 0x1D0, u, K);
        const __m128i al = _mm_cvttps_epi32(_mm_fmadd_ps(_mm_cvtepi32_ps(_mm_srli_epi32(col, 24)), _mm_set1_ps(d4_mul(fade, d4_f(0x3F7FFFFFu))), half));
        col = _mm_or_si128(_mm_and_si128(col, _mm_set1_epi32(0xFFFFFF)), _mm_slli_epi32(al, 24));   /* memory order */
        __m128 r0 = _mm_castsi128_ps(_mm_or_si128(_mm_slli_epi32(hx, 16), hy)), r1 = _mm_castsi128_ps(_mm_or_si128(_mm_slli_epi32(hz, 16), hu));
        __m128 r2 = _mm_castsi128_ps(_mm_shuffle_epi8(col, D4_BSWAP)), r3 = _mm_setzero_ps(); _MM_TRANSPOSE4_PS(r0, r1, r2, r3);
        const __m128i tl[4] = { _mm_castps_si128(r0), _mm_castps_si128(r1), _mm_castps_si128(r2), _mm_castps_si128(r3) };
        uint8_t* V = ls + verts + nv * 28; nv += npt;
        for (uint32_t k = 0; k < npt; k++, V += 28) { const __m128i h = _mm_castps_si128(p[k]); d4_wq(V, h); d4_wq(V + 12, _mm_alignr_epi8(tl[k], h, 12)); }
    }
    g[98] = spu__fst(bmin); g[99] = spu__fst(bmax); g[105] = spu__vo(_mm_set1_epi32((int)n)); g[119] = spu__vo(_mm_set1_epi32((int)nv));
    return 1;
}

/* 0 = same: what the code at 0x6F38 reads, and all local store but the dead part of the stack */
static int trail_diff(const u128* g, const uint8_t* ls, const u128* ng, const uint8_t* nls, int show)
{
    int bad = 0; const uint32_t sp = g[1]._u32[0];
#define TR_CMP(r, l) do { if (g[r]._u32[l] != ng[r]._u32[l]) { if (show) fprintf(stderr, "[NATIVE] trail_loop MISMATCH r%d.%d native %08X original %08X\n", r, l, ng[r]._u32[l], g[r]._u32[l]); bad++; } } while (0)
    TR_CMP(105, 0); TR_CMP(119, 0); for (int l = 0; l < 3; l++) { TR_CMP(98, l); TR_CMP(99, l); }
#undef TR_CMP
    for (uint32_t a = 0; a < SPU_LS_SIZE; a += 4) {
        if (a - (sp - 0x800) < 0x9E0 || !memcmp(ls + a, nls + a, 4)) continue;
        if (show && bad < 8) fprintf(stderr, "[NATIVE] trail_loop MISMATCH LS 0x%05X native %08X original %08X (pool %05X, emitter %05X, points %05X)\n", a, d4_r32(nls + a), d4_r32(ls + a), g[97]._u32[0], g[82]._u32[0], g[125]._u32[0]);
        bad++;
    }
    return bad;
}
