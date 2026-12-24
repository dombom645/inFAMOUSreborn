/* local: the commands of the animation job (jobmod_6cbbde2f1bfc), by hand.
 *
 * A pose is 48 bytes a joint: scale, turn (quaternion), place. Joint matrices are 64 bytes: three rows (axes and place),
 * then the scale. Poses are handled four joints a group; most commands here take two groups at a time.
 *
 * A command's halfwords: a0 = how many, a1.. = addresses: the low 4 bits pick a base from r4, the rest is the offset.
 * The operations and their order are the original's, so the results are the same bits (see hand8.h). */
#pragma once
#include "../hand8.h"

typedef __m256 av;
D4_INL void an_w32(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
#define AV(f)          _mm256_set1_ps(f)
#define AF(u)          _mm256_castsi256_ps(_mm256_set1_epi32((int)(u)))
#define A_MUL(a, b)    _mm256_mul_ps(a, b)
#define A_ADD(a, b)    _mm256_add_ps(a, b)
#define A_FMA(a, b, c) _mm256_fmadd_ps(a, b, c)       /* a b + c */
#define A_FNMS(a, b, c) _mm256_fnmadd_ps(a, b, c)     /* c - a b */
#define A_GT(a, b)     _mm256_cmp_ps(a, b, _CMP_GT_OQ)
#define A_SEL(a, b, m) _mm256_blendv_ps(a, b, m)      /* m ? b : a */
#define A_SIGN         AF(0x80000000u)
#define AN_READY()     do { s_spu_nat_void = 1; if (__builtin_expect(!s_h8_ready, 0)) h8_init(); } while (0)

D4_INL uint32_t an_h(const u128* q, int k) { return q->_u32[k >> 1] >> (k & 1 ? 0 : 16) & 0xFFFFu; }
D4_INL uint32_t an_addr(const spu_context* ctx, int k)      /* argument k as an address */
{
    const uint32_t h = an_h(&ctx->gpr[3], k), n = h & 15, w = n >> 2, s = (n & 3) * 8;
    const uint32_t* b = ctx->gpr[4]._u32;
    return (h & 0xFFF0u) + (s ? b[w] << s | b[(w + 1) & 3] >> (32 - s) : b[w]);
}
D4_INL uint32_t an_sx(const spu_context* ctx, int k) { return (uint32_t)(int32_t)(int16_t)an_h(&ctx->gpr[3], k); }
#define Q(x) (ls + ((x) & 0x3FFF0u))
D4_INL void an_spare(spu_context* ctx, uint32_t at, uint32_t n);
D4_INL uint32_t an_w(const uint8_t* ls, uint32_t a) { return d4_r32(Q(a)); }

D4_INL av av2(const uint8_t* a, const uint8_t* b) { return h8_finq(h8_rq2(a, b)); }
typedef struct { av x, y, z, w; } a4;
D4_INL a4 a4_flip(av a, av b, av c, av d) { h8_transpose(&a, &b, &c, &d); a4 r = { a, b, c, d }; return r; }

/* ---- turns between two quaternions (0x9978 and 0x5590): sin(angle (1 - t)) A + sin(angle t) B, over the sine ---- */
D4_INL av an_sine(av a, av rs)              /* sin(a) rs */
{
    const av a2 = A_MUL(a, a);
    const av q = A_MUL(A_FMA(A_FMA(a2, AF(0xB9426D4D), AF(0x3C0838B4)), a2, AF(0xBE2AA8EB)), a2), m = A_MUL(a, rs);
    return A_FMA(m, q, m);
}
D4_INL a4 an_slerp(const a4* A, const a4* B, av t, const int cmd16)
{
    const av d = A_FMA(A->w, B->w, A_FMA(A->z, B->z, A_FMA(A->y, B->y, A_MUL(A->x, B->x)))), d2 = A_MUL(d, d), nd = _mm256_or_ps(d, A_SIGN);
    av s2 = A_FNMS(d, d, AV(1.0f));
    if (cmd16) s2 = A_SEL(s2, AF(0x34000000), A_GT(AF(0xBF7FFFFEu), nd));
    else       s2 = A_SEL(s2, AF(0x347FFFFF), A_GT(d2, AF(0x3F7FFFFE)));
    const av wide = A_GT(s2, d2), u = A_SEL(s2, d2, wide), e = h8_rsqrt_est(s2), r = A_MUL(e, s2);
    const av poly = A_FMA(A_FMA(A_FMA(A_FMA(u, AF(0x3D8BAB9D), AF(0x3D0F5C29)), u, AF(0x3D99999A)), u, AF(0x3E2AAAAB)), u, AV(1.0f));
    const av rs = A_FMA(A_FNMS(r, e, AV(1.0f)), A_MUL(e, AV(0.5f)), e), s = A_MUL(rs, s2);
    const av ang = A_FMA(poly, A_SEL(s, nd, wide), _mm256_and_ps(wide, AF(0x3FC90FDB)));
    const av wb = _mm256_xor_ps(an_sine(A_MUL(ang, t), rs), _mm256_and_ps(d, A_SIGN)), wa = an_sine(A_FNMS(ang, t, ang), rs);
    a4 o = { A_FMA(B->x, wb, A_MUL(A->x, wa)), A_FMA(B->y, wb, A_MUL(A->y, wa)), A_FMA(B->z, wb, A_MUL(A->z, wa)), A_FMA(B->w, wb, A_MUL(wa, A->w)) };
    return o;
}

/* 16 (0x9978): a0 pairs of quaternions, side by side -> between them, written to the listed joints */
static void nat_an16_pairs(spu_context* ctx)
{
    AN_READY(); uint8_t* const ls = ctx->ls;
    const uint32_t c = an_addr(ctx, 1), S = an_w(ls, c) + an_sx(ctx, 3), I = an_addr(ctx, 2), D = an_w(ls, c + 0x20), n = ((an_h(&ctx->gpr[3], 0) & 0x7FF) + 3) / 4;
    const av t = av2(Q(c + 0x40), Q(c + 0x40));
    for (uint32_t g = 0; g < n; g += 2) {
        const uint32_t h = g + 1 < n ? g + 1 : g; const uint8_t *p = Q(S + g * 128), *q = Q(S + h * 128);
        const a4 A = a4_flip(av2(p, q), av2(p + 32, q + 32), av2(p + 64, q + 64), av2(p + 96, q + 96));
        const a4 B = a4_flip(av2(p + 16, q + 16), av2(p + 48, q + 48), av2(p + 80, q + 80), av2(p + 112, q + 112));
        const a4 r = an_slerp(&A, &B, t, 1), o = a4_flip(r.x, r.y, r.z, r.w);
        const uint8_t *i = ls + ((I + g * 8) & 0x3FFF8u), *j = ls + ((I + h * 8) & 0x3FFF8u);
        h8_wq2(Q(D + d4_r16(i)), Q(D + d4_r16(j)), _mm256_castps_si256(o.x)); h8_wq2(Q(D + d4_r16(i + 2)), Q(D + d4_r16(j + 2)), _mm256_castps_si256(o.y));
        h8_wq2(Q(D + d4_r16(i + 4)), Q(D + d4_r16(j + 4)), _mm256_castps_si256(o.z)); h8_wq2(Q(D + d4_r16(i + 6)), Q(D + d4_r16(j + 6)), _mm256_castps_si256(o.w));
    }
}

/* 0x5240 (straight, normalised) and 0x5590 (along the arc): the poses r7 and r8 mixed into r9 for the joints listed at
 * r4, r3 groups of four; a group's weights at r5, r6 bytes apart. Joint r10 is where the original's loop start-up writes. */
D4_INL void an_mix(spu_context* ctx, const int arc)
{
    AN_READY(); uint8_t* const ls = ctx->ls;
    const int32_t n = (int16_t)ctx->gpr[3]._u32[0];
    const uint32_t I = ctx->gpr[4]._u32[0], W = ctx->gpr[5]._u32[0], dW = ctx->gpr[6]._u32[0], A = ctx->gpr[7]._u32[0], B = ctx->gpr[8]._u32[0], D = ctx->gpr[9]._u32[0];
    d4_wq(Q(ctx->gpr[1]._u32[0] + 16), _mm_loadu_si128((const __m128i*)&ctx->gpr[0]));      /* the return address, where the original keeps it */
    an_spare(ctx, D + (uint32_t)((int16_t)ctx->gpr[10]._u32[0] * 48), 48);
    for (int32_t g = 0; g < n; g += 2) {
        const int32_t h = g + 1 < n ? g + 1 : g;
        const uint8_t *i = ls + ((I + (uint32_t)g * 8) & 0x3FFF8u), *j = ls + ((I + (uint32_t)h * 8) & 0x3FFF8u);
        const av w = av2(Q(W + dW * (uint32_t)g), Q(W + dW * (uint32_t)h));
        uint32_t e[4], f[4]; for (int k = 0; k < 4; k++) { e[k] = d4_r16(i + 2 * k); f[k] = d4_r16(j + 2 * k); }
        av s[4], p[4], qa[4], qb[4];
#define LERP(k, W1) do {                                                                                                     \
            const av a0 = av2(Q(A + e[k]), Q(A + f[k])), a2 = av2(Q(A + 32 + e[k]), Q(A + 32 + f[k])), w1 = W1;              \
            s[k] = A_FMA(av2(Q(B + e[k]), Q(B + f[k])), w1, A_FNMS(a0, w1, a0));                                             \
            p[k] = A_FMA(av2(Q(B + 32 + e[k]), Q(B + 32 + f[k])), w1, A_FNMS(a2, w1, a2));                                   \
            qa[k] = av2(Q(A + 16 + e[k]), Q(A + 16 + f[k])); qb[k] = av2(Q(B + 16 + e[k]), Q(B + 16 + f[k])); } while (0)
        LERP(0, _mm256_shuffle_ps(w, w, 0x00)); LERP(1, _mm256_shuffle_ps(w, w, 0x55)); LERP(2, _mm256_shuffle_ps(w, w, 0xAA)); LERP(3, _mm256_shuffle_ps(w, w, 0xFF));
#undef LERP
        const a4 qA = a4_flip(qa[0], qa[1], qa[2], qa[3]), qB = a4_flip(qb[0], qb[1], qb[2], qb[3]);
        a4 r;
        if (arc) r = an_slerp(&qA, &qB, w, 0);
        else {
            const av d = A_FMA(qA.w, qB.w, A_FMA(qA.z, qB.z, A_FMA(qB.y, qA.y, A_MUL(qA.x, qB.x)))), v = _mm256_xor_ps(_mm256_and_ps(d, A_SIGN), w);
            const av x = A_FMA(v, qB.x, A_FNMS(qA.x, w, qA.x)), y = A_FMA(v, qB.y, A_FNMS(qA.y, w, qA.y)), z = A_FMA(v, qB.z, A_FNMS(qA.z, w, qA.z)), u = A_FMA(v, qB.w, A_FNMS(qA.w, w, qA.w));
            const av q = A_FMA(u, u, A_FMA(z, z, A_FMA(y, y, A_MUL(x, x)))), es = h8_rsqrt_est(q), m = A_FMA(A_FNMS(es, A_MUL(q, es), AV(1.0f)), A_MUL(es, AV(0.5f)), es);
            r.x = A_MUL(x, m); r.y = A_MUL(y, m); r.z = A_MUL(z, m); r.w = A_MUL(u, m);
        }
        const a4 o = a4_flip(r.x, r.y, r.z, r.w); const av oq[4] = { o.x, o.y, o.z, o.w };
        for (int k = 0; k < 4; k++) {
            h8_wq2(Q(D + e[k]), Q(D + f[k]), _mm256_castps_si256(s[k])); h8_wq2(Q(D + 16 + e[k]), Q(D + 16 + f[k]), _mm256_castps_si256(oq[k]));
            h8_wq2(Q(D + 32 + e[k]), Q(D + 32 + f[k]), _mm256_castps_si256(p[k]));
        }
    }
}
static void nat_an_mix(spu_context* ctx)    { an_mix(ctx, 0); }
static void nat_an_mixarc(spu_context* ctx) { an_mix(ctx, 1); }

/* 30 (0xB0D0): a0 pairs of turns given as axis * half angle, in place -> quaternions, turned by the pair's two s16
 * quaternions (one from each side) */
static void nat_an30_turns(spu_context* ctx)
{
    AN_READY(); uint8_t* const ls = ctx->ls;
    const uint32_t D = an_w(ls, an_addr(ctx, 1)) + an_sx(ctx, 3), S = an_addr(ctx, 2), n = ((an_h(&ctx->gpr[3], 0) & 0x7FF) + 1) / 2;
    for (uint32_t g = 0; g < n; g += 2) {
        const uint32_t h = g + 1 < n ? g + 1 : g; uint8_t *p = Q(D + g * 64), *q = Q(D + h * 64);
        const a4 v = a4_flip(av2(p, q), av2(p + 16, q + 16), av2(p + 32, q + 32), av2(p + 48, q + 48));
        const __m256i i0 = h8_rq2(Q(S + g * 32), Q(S + h * 32)), i1 = h8_rq2(Q(S + g * 32 + 16), Q(S + h * 32 + 16));
        const av k15 = AV(1.0f / 32768.0f);
        const av h0 = A_MUL(_mm256_cvtepi32_ps(_mm256_srai_epi32(i0, 16)), k15), h1 = A_MUL(_mm256_cvtepi32_ps(_mm256_srai_epi32(i1, 16)), k15);
        const av l0 = A_MUL(_mm256_cvtepi32_ps(_mm256_srai_epi32(_mm256_slli_epi32(i0, 16), 16)), k15), l1 = A_MUL(_mm256_cvtepi32_ps(_mm256_srai_epi32(_mm256_slli_epi32(i1, 16), 16)), k15);
        const av ax = _mm256_shuffle_ps(h0, h1, 0x00), ay = _mm256_shuffle_ps(h0, h1, 0x55), az = _mm256_shuffle_ps(h0, h1, 0xAA), aw = _mm256_shuffle_ps(h0, h1, 0xFF);
        const av bx = _mm256_shuffle_ps(l0, l1, 0x00), by = _mm256_shuffle_ps(l0, l1, 0x55), bz = _mm256_shuffle_ps(l0, l1, 0xAA), bw = _mm256_shuffle_ps(l0, l1, 0xFF);
        const av a2 = A_FMA(v.z, v.z, A_FMA(v.y, v.y, A_MUL(v.x, v.x)));
        const av si = A_FMA(A_FMA(A_FMA(a2, AF(0xB94242D3), AF(0x3C08453F)), a2, AF(0xBE2AAAAB)), a2, AV(1.0f));
        const av c = A_FMA(A_FMA(A_FMA(a2, AF(0xBAA6A55D), AF(0x3D2A14C8)), a2, AV(-0.5f)), a2, AV(1.0f));
        const av x = A_MUL(v.x, si), y = A_MUL(si, v.y), z = A_MUL(v.z, si);
        /* v * a */
        const av tx = A_FNMS(ax, z, A_FMA(y, aw, A_FMA(x, az, A_MUL(c, ay))));      /* used as y */
        const av tz = A_FMA(z, aw, A_FMA(y, ax, A_FNMS(x, ay, A_MUL(c, az))));
        const av tw = A_FNMS(z, az, A_FNMS(y, ay, A_FNMS(x, ax, A_MUL(c, aw))));
        const av tq = A_FMA(z, ay, A_FNMS(y, az, A_FMA(x, aw, A_MUL(ax, c))));      /* used as x */
        /* b * that */
        const av ox = A_FMA(tx, bz, A_FNMS(by, tz, A_FMA(bx, tw, A_MUL(bw, tq))));
        const av oy = A_FNMS(bz, tq, A_FMA(tw, by, A_FMA(bx, tz, A_MUL(bw, tx))));
        const av oz = A_FMA(tw, bz, A_FMA(tq, by, A_FNMS(tx, bx, A_MUL(bw, tz))));
        const av ow = A_FNMS(tz, bz, A_FNMS(tx, by, A_FNMS(bx, tq, A_MUL(bw, tw))));
        const a4 o = a4_flip(ox, oy, oz, ow);
        h8_wq2(p, q, _mm256_castps_si256(o.x)); h8_wq2(p + 16, q + 16, _mm256_castps_si256(o.y));
        h8_wq2(p + 32, q + 32, _mm256_castps_si256(o.z)); h8_wq2(p + 48, q + 48, _mm256_castps_si256(o.w));
    }
}

/* 22 (0x5948): a0 packed vectors (3 half floats) behind their list of targets -> x y z 0 */
static void nat_an22_halves(spu_context* ctx)
{
    AN_READY(); uint8_t* const ls = ctx->ls;
    const uint32_t D = an_w(ls, an_addr(ctx, 1) + 0x20), L = an_addr(ctx, 2), a0 = an_h(&ctx->gpr[3], 0), n = ((a0 & 0x7FFF) + 7) / 8;
    const uint8_t *l = Q(L), *s = Q(L + ((a0 * 2) & 0xFFFFu));
    const __m128i pick = _mm_setr_epi8(-1, -1, 1, 0, -1, -1, 3, 2, -1, -1, 5, 4, -1, -1, -1, -1);
    for (uint32_t g = 0; g < n; g++, l += 16, s += 48) {
        for (int k = 0; k < 8; k += 2) {
            const uint8_t *p = s + k * 6, *q = p + 6;
            const __m256i w = _mm256_shuffle_epi8(_mm256_inserti128_si256(_mm256_castsi128_si256(_mm_loadl_epi64((const __m128i*)p)),
                k == 6 ? _mm_srli_si128(_mm_loadl_epi64((const __m128i*)(q - 2)), 2) : _mm_loadl_epi64((const __m128i*)q), 1), _mm256_broadcastsi128_si256(pick));
            const av f = A_MUL(_mm256_castsi256_ps(_mm256_andnot_si256(H8_I(0x70000000), _mm256_srai_epi32(w, 3))), AF(0x77800000));
            h8_wq2(Q(D + d4_r16(l + 2 * k)), Q(D + d4_r16(l + 2 * k + 2)), _mm256_castps_si256(f));
        }
    }
}

/* 24 (0x5DE8): a0 packed quaternions (48 bits: the three small parts and which one is missing) behind their list of targets */
static void nat_an24_quats(spu_context* ctx)
{
    AN_READY(); uint8_t* const ls = ctx->ls;
    const uint32_t D = an_w(ls, an_addr(ctx, 1) + 0x20), L = an_addr(ctx, 2), a0 = an_h(&ctx->gpr[3], 0), n = (a0 + 7) / 8;
    const uint8_t *l = Q(L), *s = Q(L + a0 * 2);
    static const SPU_ALIGN16 int8_t order[4][16] = {   /* where x y z w come from, stored big-endian */
        { 15,14,13,12, 7,6,5,4, 11,10,9,8, 3,2,1,0 }, { 3,2,1,0, 15,14,13,12, 11,10,9,8, 7,6,5,4 }, { 3,2,1,0, 7,6,5,4, 15,14,13,12, 11,10,9,8 }, { 3,2,1,0, 7,6,5,4, 11,10,9,8, 15,14,13,12 } };
    for (uint32_t g = 0; g < n; g++, l += 16, s += 48) {
        const __m256i two = _mm256_inserti128_si256(_mm256_castsi128_si256(_mm_loadu_si128((const __m128i*)s)), _mm_loadu_si128((const __m128i*)(s + 24)), 1);
        const __m128i t0 = _mm_loadl_epi64((const __m128i*)(s + 16)), t1 = _mm_loadl_epi64((const __m128i*)(s + 40));
        const __m256i tail = _mm256_inserti128_si256(_mm256_castsi128_si256(t0), t1, 1);
        /* the four 6-byte codes of each half: first halfword, and the other 32 bits */
        const __m256i a = _mm256_or_si256(_mm256_shuffle_epi8(two, _mm256_broadcastsi128_si256(_mm_setr_epi8(1,0,-1,-1, 7,6,-1,-1, 13,12,-1,-1, -1,-1,-1,-1))),
                                          _mm256_shuffle_epi8(tail, _mm256_broadcastsi128_si256(_mm_setr_epi8(-1,-1,-1,-1, -1,-1,-1,-1, -1,-1,-1,-1, 3,2,-1,-1))));
        const __m256i v = _mm256_or_si256(_mm256_shuffle_epi8(two, _mm256_broadcastsi128_si256(_mm_setr_epi8(5,4,3,2, 11,10,9,8, -1,-1,15,14, -1,-1,-1,-1))),
                                          _mm256_shuffle_epi8(tail, _mm256_broadcastsi128_si256(_mm_setr_epi8(-1,-1,-1,-1, -1,-1,-1,-1, 1,0,-1,-1, 7,6,5,4))));
        const av m = AF(0xBF3504F3u), f0 = A_FMA(_mm256_cvtepi32_ps(a), AF(0x37B504F3), m), f1 = A_FMA(_mm256_cvtepi32_ps(_mm256_srli_epi32(v, 17)), AF(0x383504F3), m);
        const av f2 = A_FMA(_mm256_cvtepi32_ps(_mm256_and_si256(_mm256_srli_epi32(v, 2), H8_I(0x7FFF))), AF(0x383504F3), m);
        const av q = A_FNMS(f0, f0, A_FNMS(f1, f1, A_FNMS(f2, f2, AV(1.0f)))), e = h8_rsqrt_est(q);
        const av f3 = A_MUL(q, A_FMA(A_MUL(AV(0.5f), e), A_FNMS(e, A_MUL(q, e), AV(1.0f)), e));
        const a4 o = a4_flip(f0, f1, f2, f3); const av oq[4] = { o.x, o.y, o.z, o.w };
        SPU_ALIGN16 uint32_t sel[8]; _mm256_storeu_si256((__m256i*)sel, _mm256_and_si256(v, H8_I(3)));
        for (int k = 0; k < 4; k++) {
            _mm_storeu_si128((__m128i*)Q(D + d4_r16(l + 2 * k)), _mm_shuffle_epi8(_mm_castps_si128(_mm256_castps256_ps128(oq[k])), _mm_load_si128((const __m128i*)order[sel[k]])));
            _mm_storeu_si128((__m128i*)Q(D + d4_r16(l + 2 * k + 8)), _mm_shuffle_epi8(_mm_castps_si128(_mm256_extractf128_ps(oq[k], 1)), _mm_load_si128((const __m128i*)order[sel[k + 4]])));
        }
    }
}

/* 40 (0x9C18): joint matrices from poses, a0 groups of four, parents first. A joint's word: its own place * 16 (high half),
 * its parent's (low half); bit 0: the parent's scale is left out of the turn (not out of the place) */
D4_INL __m128 an_q(const uint8_t* p) { return d4_finq(d4_rq(p)); }
D4_INL void an_flip4(__m128* a, __m128* b, __m128* c, __m128* d) { __m128 x = *a, y = *b, z = *c, w = *d; _MM_TRANSPOSE4_PS(x, y, z, w); *a = x; *b = y; *c = z; *d = w; }
static void nat_an40_joints(spu_context* ctx)
{
    AN_READY(); uint8_t* const ls = ctx->ls;
    const uint32_t c = an_addr(ctx, 1), P = an_w(ls, c) - 48, M = an_w(ls, c + 16), n = an_h(&ctx->gpr[3], 0);
    const uint8_t* l = Q(an_addr(ctx, 2));
    {   /* place 0 is the root: no turn, no move, scale 1 */
        const __m128 e = _mm_set1_ps(1.0f), o = _mm_setzero_ps();
        d4_wq(Q(M), _mm_castps_si128(_mm_blend_ps(o, e, 1))); d4_wq(Q(M + 16), _mm_castps_si128(_mm_blend_ps(o, e, 2)));
        d4_wq(Q(M + 32), _mm_castps_si128(_mm_blend_ps(o, e, 4))); d4_wq(Q(M + 48), _mm_castps_si128(e));
    }
#define F4(a, b, c) _mm_fmadd_ps(a, b, c)
#define N4(a, b, c) _mm_fnmadd_ps(a, b, c)
#define M4(a, b)    _mm_mul_ps(a, b)
    for (uint32_t g = 0; g < n; g++, l += 16) {
        uint8_t *m[4]; const uint8_t *p[4], *u[4];
        const __m128i ids = d4_rq(l);
        for (int k = 0; k < 4; k++) {
            const uint32_t x = d4_r32(l + 4 * k), y = x << 2 | x >> 30;
            u[k] = Q(M + (y & 0x3FFFFu)); m[k] = Q(M + (y >> 16 | (y & 3) << 16)); p[k] = Q(P + (x >> 15) + (x >> 16));
        }
        __m128 sx = an_q(u[0] + 48), sy = an_q(u[1] + 48), sz = an_q(u[2] + 48), sw = an_q(u[3] + 48); an_flip4(&sx, &sy, &sz, &sw);
        __m128 x = an_q(p[0] + 16), y = an_q(p[1] + 16), z = an_q(p[2] + 16), w = an_q(p[3] + 16); an_flip4(&x, &y, &z, &w);
        __m128 tx = an_q(p[0] + 32), ty = an_q(p[1] + 32), tz = an_q(p[2] + 32), tw = an_q(p[3] + 32); an_flip4(&tx, &ty, &tz, &tw);
        tx = M4(tx, sx); ty = M4(sy, ty); tz = M4(tz, sz);
        const __m128 one = _mm_set1_ps(1.0f), off = _mm_castsi128_ps(_mm_slli_epi32(ids, 31));
        sx = _mm_blendv_ps(sx, one, off); sy = _mm_blendv_ps(sy, one, off); sz = _mm_blendv_ps(sz, one, off);
        const __m128 sx2 = _mm_add_ps(sx, sx), sy2 = _mm_add_ps(sy, sy), sz2 = _mm_add_ps(sz, sz);
        const __m128 xx = M4(x, x), yy = M4(y, y), xy = M4(x, y), xz = M4(x, z), zy = M4(z, y);
        const __m128 a0 = N4(sx2, F4(z, z, yy), sx), a1 = M4(sy2, F4(z, w, xy)), a2 = M4(sz2, N4(y, w, xz));
        const __m128 b0 = M4(sx2, N4(w, z, xy)), b1 = N4(F4(z, z, xx), sy2, sy), b2 = M4(sz2, F4(x, w, zy));
        const __m128 c0 = M4(sx2, F4(y, w, xz)), c1 = M4(N4(x, w, zy), sy2), c2 = N4(sz2, F4(y, y, xx), sz);
        __m128 o[3][4];
        for (int r = 0; r < 3; r++) {
            __m128 e = an_q(u[0] + 16 * r), f = an_q(u[1] + 16 * r), h = an_q(u[2] + 16 * r), t = an_q(u[3] + 16 * r); an_flip4(&e, &f, &h, &t);
            o[r][0] = F4(h, a2, F4(f, a1, M4(e, a0))); o[r][1] = F4(h, b2, F4(f, b1, M4(e, b0)));
            o[r][2] = F4(h, c2, F4(f, c1, M4(c0, e))); o[r][3] = F4(h, tz, F4(f, ty, F4(e, tx, t)));
            an_flip4(&o[r][0], &o[r][1], &o[r][2], &o[r][3]);
        }
        for (int k = 0; k < 4; k++) {
            const __m128i s = _mm_loadu_si128((const __m128i*)p[k]);
            d4_wq(m[k], _mm_castps_si128(o[0][k])); d4_wq(m[k] + 16, _mm_castps_si128(o[1][k])); d4_wq(m[k] + 32, _mm_castps_si128(o[2][k]));
            _mm_storeu_si128((__m128i*)(m[k] + 48), s);
        }
    }
#undef F4
#undef N4
#undef M4
}

/* 55 (0x80B8): a0 joint matrices (without their scale) times one matrix, turned to columns
 * 56 (0x8248): a0 joint matrices times rest matrices (48 bytes), then one matrix, turned to columns */
D4_INL __m128 an_1(__m128 v)      { return _mm_blend_ps(v, _mm_set1_ps(1.0f), 8); }
D4_INL av     an_12(__m128 v)     { return _mm256_permutevar8x32_ps(_mm256_castps128_ps256(v), _mm256_setr_epi32(0, 0, 0, 0, 1, 1, 1, 1)); }
D4_INL av     an_34(__m128 v)     { return _mm256_permutevar8x32_ps(_mm256_castps128_ps256(v), _mm256_setr_epi32(2, 2, 2, 2, 3, 3, 3, 3)); }
static void nat_an55_columns(spu_context* ctx)
{
    AN_READY(); uint8_t* const ls = ctx->ls;
    const uint32_t S = an_addr(ctx, 1), C = an_addr(ctx, 2), D = an_addr(ctx, 3), n = an_h(&ctx->gpr[3], 0);
    __m128 x = an_q(Q(C)), y = an_q(Q(C + 16)), z = an_q(Q(C + 32)), w = _mm_setr_ps(0, 0, 0, 1); an_flip4(&x, &y, &z, &w);
    const av X = _mm256_set_m128(x, x), Y = _mm256_set_m128(y, y), Z = _mm256_set_m128(z, z), W = _mm256_set_m128(w, _mm_setzero_ps());
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t* s = Q(S + i * 64); uint8_t* d = Q(D + i * 64);
        const __m128 k = an_1(an_q(s + 48)), a = _mm_mul_ps(an_q(s), k), b = _mm_mul_ps(k, an_q(s + 16)), c = _mm_mul_ps(k, an_q(s + 32));
        const av lo = A_FMA(Z, an_12(c), A_FMA(an_12(b), Y, A_MUL(an_12(a), X)));
        const av a3 = an_34(a), hx = _mm256_blend_ps(A_MUL(a3, X), A_FMA(a3, X, W), 0xF0), hi = A_FMA(an_34(c), Z, A_FMA(an_34(b), Y, hx));
        h8_wq2(d, d + 16, _mm256_castps_si256(lo)); h8_wq2(d + 32, d + 48, _mm256_castps_si256(hi));
    }
}
D4_INL av an_row(av b0, av b1, av b2, av t)      /* t.x b0 + t.y b1 + t.z b2, t.w on top of the last */
{
    return A_FMA(b2, _mm256_shuffle_ps(t, t, 0xAA), A_FMA(b1, _mm256_shuffle_ps(t, t, 0x55), A_FMA(b0, _mm256_shuffle_ps(t, t, 0x00), _mm256_blend_ps(_mm256_setzero_ps(), t, 0x88))));
}
static void nat_an56_skin(spu_context* ctx)
{
    AN_READY(); uint8_t* const ls = ctx->ls;
    const uint32_t S = an_addr(ctx, 1), R = an_addr(ctx, 2), C = an_addr(ctx, 3), D = an_addr(ctx, 4), n = an_h(&ctx->gpr[3], 0);
    const av c0 = av2(Q(C), Q(C)), c1 = av2(Q(C + 16), Q(C + 16)), c2 = av2(Q(C + 32), Q(C + 32)), one = AV(1.0f), last = _mm256_blend_ps(_mm256_setzero_ps(), one, 0x88);
    for (uint32_t i = 0; i < n; i += 2) {
        const uint32_t j = i + 1 < n ? i + 1 : i;
        const uint8_t *s = Q(S + i * 64), *t = Q(S + j * 64), *r = Q(R + i * 48), *q = Q(R + j * 48);
        const av k = _mm256_blend_ps(av2(s + 48, t + 48), one, 0x88), b0 = av2(r, q), b1 = av2(r + 16, q + 16), b2 = av2(r + 32, q + 32);
        const av m0 = an_row(b0, b1, b2, A_MUL(av2(s, t), k)), m1 = an_row(b0, b1, b2, A_MUL(av2(s + 16, t + 16), k)), m2 = an_row(b0, b1, b2, A_MUL(k, av2(s + 32, t + 32)));
        const a4 o = a4_flip(an_row(m0, m1, m2, c0), an_row(m0, m1, m2, c1), an_row(m0, m1, m2, c2), last);
        uint8_t *d = Q(D + i * 64), *e = Q(D + j * 64);
        h8_wq2(d, e, _mm256_castps_si256(o.x)); h8_wq2(d + 16, e + 16, _mm256_castps_si256(o.y)); h8_wq2(d + 32, e + 32, _mm256_castps_si256(o.z)); h8_wq2(d + 48, e + 48, _mm256_castps_si256(o.w));
    }
}

/* 11 (0x66B8): two bit streams with the same field lengths, cut into 16-byte pieces that each start at a field. A
 * piece is the 16 bytes at the field's first byte, turned left by the rest of the bits; its second half comes from
 * the quad where the next field starts, as in the original */
D4_INL void an_cut(uint8_t* d, const uint8_t* a, const uint8_t* b, uint32_t at, uint32_t bits)
{
    static const SPU_ALIGN16 int8_t ident[48] = { -128,-128,-128,-128,-128,-128,-128,-128,-128,-128,-128,-128,-128,-128,-128,-128, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,
                                                  -128,-128,-128,-128,-128,-128,-128,-128,-128,-128,-128,-128,-128,-128,-128,-128 };
    const __m128i x = _mm_or_si128(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)a), _mm_loadu_si128((const __m128i*)(ident + 16 + at))),
                                   _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)b), _mm_loadu_si128((const __m128i*)(ident + at))));
    const uint64_t h = __builtin_bswap64((uint64_t)_mm_cvtsi128_si64(x)), l = __builtin_bswap64((uint64_t)_mm_extract_epi64(x, 1));
    const uint64_t nh = bits ? h << bits | l >> (64 - bits) : h, nl = bits ? l << bits | h >> (64 - bits) : l;
    const uint64_t oh = __builtin_bswap64(nh), ol = __builtin_bswap64(nl);
    memcpy(d, &oh, 8); memcpy(d + 8, &ol, 8);
}
D4_INL uint32_t an_wrapw(const uint8_t* ls, uint32_t a)      /* the word at a, wrapping inside its quad */
{
    const uint8_t* q = Q(a); const uint32_t n = a & 15;
    if (n <= 12) return d4_r32(q + n);
    return (uint32_t)q[n] << 24 | (uint32_t)q[(n + 1) & 15] << 16 | (uint32_t)q[(n + 2) & 15] << 8 | q[(n + 3) & 15];
}
D4_INL uint32_t an_rol(uint32_t w, uint32_t n) { n &= 31; return n ? w << n | w >> (32 - n) : w; }
static void nat_an11_bits(spu_context* ctx)
{
    AN_READY(); uint8_t* const ls = ctx->ls;
    const uint32_t c = an_addr(ctx, 1), D = an_w(ls, c) + an_sx(ctx, 3), S = an_w(ls, c + 16) + an_sx(ctx, 4), S2 = S + an_sx(ctx, 5), L = an_addr(ctx, 2);
    const uint32_t a0 = an_h(&ctx->gpr[3], 0), step = a0 >> 13, r1 = 2 * step - 24, r2 = 2 * step + r1, r3 = 2 * step + r2, n = ((a0 & 0x7FF) + 3) / 4;
    uint32_t pos = 0;
    for (uint32_t g = 0; g < n; g++) {
        const uint32_t w = an_wrapw(ls, L + g * step), len[4] = { w >> 24, an_rol(w, r1) & 255, an_rol(w, r2) & 255, an_rol(w, r3) & 255 };
        uint8_t* d = Q(D + g * 128);
        for (int k = 0; k < 4; k++, d += 32) {
            const uint32_t next = pos + len[k], a = S + (pos >> 3), b = S + (next >> 3), e = S2 + (pos >> 3), f = S2 + (next >> 3);
            an_cut(d, Q(a), Q(b), a & 15, pos & 7); an_cut(d + 16, Q(e), Q(f), e & 15, pos & 7);
            pos = next;
        }
    }
}

/* 0x7CC0: the set bits of the quad r4 as offsets of poses (48 bytes a joint) at r5; what is left of the last quad gets joint r3 */
static void nat_an_list(spu_context* ctx)
{
    AN_READY(); uint8_t* const ls = ctx->ls;
    const uint32_t O = ctx->gpr[5]._u32[0] & 0x3FFFFu, rest = ctx->gpr[3]._u32[0] * 48;
    uint32_t o = O;
    for (int h = 0; h < 2; h++) {
        uint64_t m = (uint64_t)ctx->gpr[4]._u32[2 * h] << 32 | ctx->gpr[4]._u32[2 * h + 1];
        while (m) { const int k = __builtin_clzll(m); d4_w16(ls + o, (uint32_t)(h * 64 + k) * 48); o += 2; m &= ~(0x8000000000000000ull >> k); }
    }
    an_spare(ctx, o + 16, 16);
    do { d4_w16(ls + o, rest); o += 2; } while (o & 15);
}

/* 27 (0x6DC0): a0 poses' worth of packed vectors, in place -> x y z 0. A group is two items (A, B) of two vectors each;
 * an item's bytes 0, 1 and 3 say how many bits x, y and z take, byte 2 where z starts; the top two bits of bytes 0, 1
 * and 3 say which part of the item before is added to x, y and z (0: none, else 1 + the part): value = bits * scale + offset + that part */
D4_INL __m256i an27_bits(__m256i q, uint32_t b)      /* the three fields of the quads in both lanes, whole numbers as floats */
{
    const uint32_t n0 = b >> 24 & 63, n1 = b >> 16 & 63, n2 = b >> 8 & 63, n3 = b & 63;
    const __m128i at = _mm_add_epi8(_mm_setr_epi8(3,2,1,0, 3,2,1,0, 3,2,1,0, -128,-128,-128,-128), _mm_setr_epi32(0, (int)((n0 >> 3) * 0x01010101u), (int)((n2 >> 3) * 0x01010101u), 0));
    const __m128i rot = _mm_setr_epi32((int)(n0 & 31), (int)((n1 + (n0 & 7)) & 31), (int)((n3 + (n2 & 7)) & 31), 0);
    const __m256i r = _mm256_broadcastsi128_si256(rot), v = _mm256_shuffle_epi8(q, _mm256_broadcastsi128_si256(at));
    const __m256i f = _mm256_or_si256(_mm256_sllv_epi32(v, r), _mm256_srlv_epi32(v, _mm256_sub_epi32(H8_I(32), r)));
    const __m256i one = H8_I(1), m = _mm256_sub_epi32(_mm256_sllv_epi32(one, _mm256_broadcastsi128_si256(_mm_setr_epi32((int)n0, (int)n1, (int)n3, 0))), one);
    return _mm256_and_si256(f, m);
}
D4_INL av an_uf(__m256i v)       /* unsigned to float, cut */
{
    return A_FMA(_mm256_cvtepi32_ps(_mm256_srli_epi32(v, 16)), AV(65536.0f), _mm256_cvtepi32_ps(_mm256_and_si256(v, H8_I(0xFFFF))));
}
D4_INL av an27_item(av prev, const uint8_t* q, const uint8_t* par, uint32_t b, const int is_b)
{
    const __m256i raw = _mm256_shuffle_epi8(_mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i*)par)),
                                            _mm256_setr_epi8(3,2,1,0, 5,4,3,2, 7,6,5,4, -1,-1,-1,-1, 11,10,9,8, 13,12,11,10, 15,14,13,12, -1,-1,-1,-1));
    const __m256i w = _mm256_sllv_epi32(_mm256_and_si256(raw, _mm256_setr_epi32((int)0xFFFFFC00, 0x03FFFFE0, -1, 0, (int)0xFFFFFC00, 0x03FFFFE0, -1, 0)), _mm256_setr_epi32(0, 6, 11, 0, 0, 6, 11, 0));
    const __m128 sc = d4_finq(_mm_srli_epi32(_mm256_castsi256_si128(w), 1)), of = d4_finq(_mm256_extracti128_si256(w, 1));
    const __m128i c = _mm_setr_epi32((int)(b >> 30), (int)(b >> 22 & 3), (int)(b >> 6 & 3), 0), use = _mm_cmpgt_epi32(c, _mm_setzero_si128());
    const av add = _mm256_and_ps(_mm256_permutevar_ps(prev, _mm256_broadcastsi128_si256(_mm_sub_epi32(c, _mm_set1_epi32(1)))), _mm256_castsi256_ps(_mm256_broadcastsi128_si256(use)));
    const av f = an_uf(an27_bits(_mm256_loadu_si256((const __m256i*)q), b)), S = _mm256_set_m128(sc, sc), O = _mm256_set_m128(of, of);
    return is_b ? A_ADD(A_FMA(f, S, O), add) : A_FMA(f, S, A_ADD(O, add));      /* the original adds in this order */
}
static void nat_an27_unpack(spu_context* ctx)
{
    AN_READY(); uint8_t* const ls = ctx->ls;
    const uint32_t D = an_w(ls, an_addr(ctx, 1)) + an_sx(ctx, 3), L = an_addr(ctx, 2), a0 = an_h(&ctx->gpr[3], 0), W = L + (a0 << 4 & 0xFFFF), step = a0 >> 13, n = ((a0 & 0x7FF) + 1) / 2;
    av v = _mm256_setzero_ps();
    for (uint32_t g = 0; g < n; g++) {
        uint8_t* d = Q(D + g * 64); const uint8_t *par = Q(L + g * 32), *q = Q(W + g * 2 * step); const uint32_t at = W + g * 2 * step;
        uint32_t a = 0, b = 0;
        for (int k = 0; k < 4; k++) { a = a << 8 | q[(at + (uint32_t)k) & 15]; b = b << 8 | q[(at + step + (uint32_t)k) & 15]; }
        v = an27_item(v, d, par, a, 0);           h8_wq2(d, d + 16, _mm256_castps_si256(v));
        v = an27_item(v, d + 32, par + 16, b, 1); h8_wq2(d + 32, d + 48, _mm256_castps_si256(v));
    }
}

/* 8 (0x6598): copy a0 bytes, by quads. 25 (0x5C18): a0 floats behind their list of targets, scattered */
static void nat_an8_copy(spu_context* ctx)
{
    s_spu_nat_void = 1; uint8_t* const ls = ctx->ls;
    const uint32_t S = an_addr(ctx, 1), D = an_addr(ctx, 2), n = (an_h(&ctx->gpr[3], 0) + 15) & ~15u;
    for (uint32_t x = 0; x < n; x += 16) _mm_storeu_si128((__m128i*)Q(D + x), _mm_loadu_si128((const __m128i*)Q(S + x)));
}
static void nat_an25_scatter(spu_context* ctx)
{
    s_spu_nat_void = 1; uint8_t* const ls = ctx->ls;
    const uint32_t D = an_w(ls, an_addr(ctx, 1) + 0x30), L = an_addr(ctx, 2), a0 = an_h(&ctx->gpr[3], 0), n = ((a0 & 0x7FFF) + 7) / 8 * 8;
    const uint8_t *l = Q(L), *s = Q(L + (a0 * 2 & 0xFFFF));
    static const uint8_t order[8] = { 1, 5, 4, 0, 6, 2, 7, 3 };      /* the original's: the last group's spare entries share one target */
    for (uint32_t g = 0; g < n; g += 8) for (int k = 0; k < 8; k++) {
        const uint32_t i = g + order[k]; uint32_t w; memcpy(&w, s + 4 * i, 4); memcpy(ls + ((D + d4_r16(l + 2 * i)) & 0x3FFFCu), &w, 4);
    }
}

/* SPU_NATIVE_FUZZ: changes of its own for each command: how many, bit widths, packed data */
static void an_fuzz(spu_context* ctx, const char* name, uint32_t (*rnd)(void))
{
    uint8_t* const ls = ctx->ls; const int op = name[6] >= '0' && name[6] <= '9' ? atoi(name + 6) : -1;
    if (op < 0) { if (!strcmp(name, "nat_an_mix") || !strcmp(name, "nat_an_mixarc")) { const int n = (int16_t)ctx->gpr[3]._u32[0]; if (n > 1) ctx->gpr[3]._u32[0] = 1 + rnd() % (uint32_t)n; }
                  if (!strcmp(name, "nat_an_list")) for (int k = 0; k < 4; k++) { const uint32_t r = rnd(); if (r & 1) ctx->gpr[4]._u32[k] = r & 2 ? rnd() : r & 4 ? 0 : 0xFFFFFFFFu; }
                  return; }
    const uint32_t w = ctx->gpr[3]._u32[0], a0 = w >> 16, big = op == 11 || op == 27 ? 0x7FF : 0x1FFF, n = a0 & big; uint32_t c = n ? 1 + rnd() % n : n;
    if (op == 8) c = (c + 15) & ~15u;
    if (op == 22 || op == 24 || op == 25) { c = (c + 7) & ~7u; if (c > n) c = n; }      /* the targets are followed by the data: whole groups */
    ctx->gpr[3]._u32[0] = ((a0 & ~big) | c) << 16 | (w & 0xFFFF);
    { char* t = s_spu_nat_fuzz_note; const uint32_t cc = an_addr(ctx, 1);
      if (op != 55 && op != 56 && op != 8) for (int k = 0; k < 4; k++) memcpy(Q(cc + 16 * k), s_spu_nat_fuzz_in + ((cc + 16 * k) & 0x3FFF0u), 16);      /* the pointers stay */
      snprintf(t, 120, "args %05X %05X %05X, words at the first %08X %08X %08X", cc & 0x3FFFF, an_addr(ctx, 2) & 0x3FFFF, an_addr(ctx, 3) & 0x3FFFF, an_w(ls, cc), an_w(ls, cc + 16), an_w(ls, cc + 32)); }
    if (op != 27 && rnd() & 1) return;
    const uint32_t L = an_addr(ctx, 2), step = a0 >> 13;
#define JUNK(from, bytes) do { for (uint32_t x = 0; x < (bytes); x += 4) if (rnd() >> 9 & 1) an_w32(ls + (((from) + x) & 0x3FFFCu), rnd()); } while (0)
    if (op == 11) for (uint32_t x = 0; x < (c + 3) / 4 * step; x++) ls[(L + x) & 0x3FFFFu] = (uint8_t)(rnd() >> 8 & 127);
    if (op == 11) { const uint32_t cc = an_addr(ctx, 1); JUNK(an_w(ls, cc + 16) + an_sx(ctx, 4), 0x400); }
    if (op == 22 || op == 24) JUNK(L + 2 * c, c * 6);
    if (op == 30) JUNK(L, c * 16);
    if (op == 27) {
        const uint32_t W = L + (((a0 & ~big) | c) << 4 & 0xFFFF); JUNK(an_w(ls, an_addr(ctx, 1)) + an_sx(ctx, 3), c * 32);
        if (step == 4) for (uint32_t i = 0; i < c + 1; i++) { uint8_t* q = ls + ((W + i * 4) & 0x3FFFCu); const uint32_t r = rnd(), t = i ? r >> 24 : 0;
            q[0] = (uint8_t)((r & 63) % 41 | (t & 3) << 6); q[1] = (uint8_t)((r >> 6 & 63) % 41 | (t >> 2 & 3) << 6); q[2] = r >> 12 & 63; q[3] = (uint8_t)((r >> 18 & 63) % 41 | (t >> 4 & 3) << 6); }
    }
#undef JUNK
}
static __attribute__((constructor)) void an_fuzz_init(void) { s_spu_nat_fuzzer = an_fuzz; }
static __attribute__((noinline, cold)) int an_poison_init(void) { const char* e = getenv("SPU_NATIVE_POISON"); return e && *e == '1'; }
/* the spare slot (see s_spu_nat_skip): with SPU_NATIVE_POISON it gets junk */
D4_INL void an_spare(spu_context* ctx, uint32_t at, uint32_t n)
{
    static int on = -1; if (__builtin_expect(on < 0, 0)) on = an_poison_init();
    s_spu_nat_skip = at & 0x3FFF0u; s_spu_nat_skipn = n;
    if (__builtin_expect(on, 0)) for (uint32_t x = 0; x < n; x++) ctx->ls[(s_spu_nat_skip + x) & 0x3FFFFu] = (uint8_t)(0x7D + 37 * x);
}

/* ---- the command loop (0xD674): whole lists without the original's dispatcher between commands. Commands without a
 * native run the original handler, called directly. Transfers (1, 3, 4), the end of the outer list and a pending
 * event go back to the original loop. */
typedef void (*an_fn)(spu_context*);
#define AN_L(at) void jobmod_6cbbde2f1bfc_e9D68_rc_spu_func_0000##at(spu_context*);
AN_L(A5F0) AN_L(A638) AN_L(A690) AN_L(63D8) AN_L(68E8) AN_L(8770) AN_L(8650) AN_L(97F0) AN_L(90C0) AN_L(9318) AN_L(94E0) AN_L(9140) AN_L(5AF8) AN_L(6040)
AN_L(6C60) AN_L(7000) AN_L(AEC0) AN_L(8F80) AN_L(8B60) AN_L(8E40) AN_L(7540) AN_L(7840) AN_L(7E00) AN_L(7F18) AN_L(9060) AN_L(6B18) AN_L(CB88) AN_L(CA18)
AN_L(BD40) AN_L(C060) AN_L(D068) AN_L(BE20) AN_L(BF18) AN_L(C570) AN_L(C7A0) AN_L(A700) AN_L(A0C0) AN_L(B480) AN_L(49C0) AN_L(A480) AN_L(8468) AN_L(B340) AN_L(6100) AN_L(7240) AN_L(4040)
AN_L(6598) AN_L(66B8) AN_L(9978) AN_L(5948) AN_L(5DE8) AN_L(5C18) AN_L(6DC0) AN_L(B0D0) AN_L(9C18) AN_L(80B8) AN_L(8248)
#undef AN_L
#define N(op, a, f) [op] = { 0x##a, f, jobmod_6cbbde2f1bfc_e9D68_rc_spu_func_0000##a }
#define O(op, a)    N(op, a, 0)
static const struct { uint16_t at; an_fn fn, lifted; } s_an_ops[62] = {
    O(5, A5F0), O(6, A638), O(7, A690), N(8, 6598, nat_an8_copy), O(9, 63D8), N(11, 66B8, nat_an11_bits), O(12, 68E8), O(13, 8770), O(14, 8650), O(15, 97F0),
    N(16, 9978, nat_an16_pairs), O(17, 90C0), O(18, 9318), O(19, 94E0), O(20, 9140), O(21, 5AF8), N(22, 5948, nat_an22_halves), O(23, 6040), N(24, 5DE8, nat_an24_quats),
    N(25, 5C18, nat_an25_scatter), O(26, 6C60), N(27, 6DC0, nat_an27_unpack), O(28, 7000), O(29, AEC0), N(30, B0D0, nat_an30_turns), O(31, 8F80), O(32, 8B60), O(33, 8E40),
    O(34, 7540), O(35, 7840), O(36, 7E00), O(37, 7F18), O(38, 9060), O(39, 6B18), N(40, 9C18, nat_an40_joints), O(41, CB88), O(42, CA18), O(43, BD40), O(44, C060), O(45, D068),
    O(46, BE20), O(47, BF18), O(48, C570), O(49, C7A0), O(50, A700), O(51, A0C0), O(52, B480), O(53, 49C0), O(54, A480), N(55, 80B8, nat_an55_columns), N(56, 8248, nat_an56_skin),
    O(57, 8468), O(58, B340), O(59, 6100), O(60, 7240), O(61, 4040),
};
#undef N
#undef O
#define AN_BASES  (ls + 0xE9D0)
#define AN_TABLE  (ls + 0xE850)
D4_INL __m128i an_g(const spu_context* ctx, int r) { return _mm_loadu_si128((const __m128i*)&ctx->gpr[r]); }
static void nat_an_loop(spu_context* ctx, const int check)
{
    uint8_t* const ls = ctx->ls;
    for (;;) {
        const uint32_t pc = ctx->gpr[81]._u32[0]; const uint8_t* q = ls + (pc & 0x3FFFFu); const uint32_t len = q[0], op = q[1];
        if (op > 61 || len > 8 || ctx->int_enable && (ctx->event_status & ctx->event_mask)) return;
        const uint32_t at = d4_r32(AN_TABLE + 4 * op);
        if (op == 2 && at == 0xD700) {            /* a list inside the list: a0 its address, a1 its data (bases 0 and 3) */
            _mm_storeu_si128((__m128i*)&ctx->gpr[3], d4_rq(q + 2)); _mm_storeu_si128((__m128i*)&ctx->gpr[4], d4_rq(AN_BASES));
            const uint32_t to = an_addr(ctx, 0), data = an_addr(ctx, 1), sp = ctx->gpr[1]._u32[0];
            d4_wq(Q(sp + 16), _mm_setr_epi32(0xD674, 0, 0, 0)); d4_wq(Q(sp - 80), an_g(ctx, 1));
            _mm_storeu_si128((__m128i*)&ctx->gpr[1], _mm_add_epi32(an_g(ctx, 1), _mm_set1_epi32(-80)));
            d4_wq(Q(sp - 48), _mm_setr_epi32((int)(pc + 2 + 2 * len), 0, 0, 0));
            memcpy(Q(sp - 32), AN_BASES, 16); memcpy(Q(sp - 16), AN_TABLE, 16);
            an_w32(AN_BASES, to); an_w32(AN_BASES + 12, data); an_w32(AN_TABLE, 0xD764);
            ctx->gpr[81]._u32[0] = to; continue;
        }
        if (op == 0 && at == 0xD764) {            /* the end of an inner list */
            const uint32_t sp = ctx->gpr[1]._u32[0];
            ctx->gpr[81]._u32[0] = d4_r32(Q(sp + 32));
            memcpy(AN_BASES, Q(sp + 48), 4); memcpy(AN_BASES + 12, Q(sp + 48) + 12, 4); memcpy(AN_TABLE, Q(sp + 64), 16);
            _mm_storeu_si128((__m128i*)&ctx->gpr[1], _mm_add_epi32(an_g(ctx, 1), _mm_set1_epi32(80)));
            continue;
        }
        if (!s_an_ops[op].lifted || at != s_an_ops[op].at) return;
        _mm_storeu_si128((__m128i*)&ctx->gpr[3], d4_rq(q + 2)); _mm_storeu_si128((__m128i*)&ctx->gpr[4], d4_rq(AN_BASES));
        ctx->gpr[81]._u32[0] = pc + 2 + 2 * len;
        if (check || !s_an_ops[op].fn) {      /* the original handler (when checking, its hook compares the native) */
            _mm_storeu_si128((__m128i*)&ctx->gpr[0], _mm_setr_epi32(0xD674, 0, 0, 0)); ctx->pc = at;
            ctx->host_depth++; s_an_ops[op].lifted(ctx); spu_drain_call(ctx, 0xD674); ctx->host_depth--;
        } else s_an_ops[op].fn(ctx);
    }
}
D4_INL void an_run(spu_context* ctx)
{
    static int off = -1;
    if (__builtin_expect(off < 0, 0)) off = spu_native_offmask("nat_an_loop");
    const int m = spu_native_mode(); if (!m || SPU_NATIVE_OFF_NOW(off) || s_spu_nat_busy || s_an_on != 0) return;
    nat_an_loop(ctx, m == 2);
}
#define AN_RUN(ctx) an_run(ctx)
#undef Q
