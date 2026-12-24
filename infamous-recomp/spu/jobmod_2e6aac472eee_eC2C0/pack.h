/* local: the vertex readers and writers of the character job (jobmod_2e6aac472eee, image 202), by hand.
 *
 * 0xA7C0 unpacks vertices stored as bit fields: four fields of r6..r9 bits a vertex, vertices back to back, big endian.
 *   A field becomes the low bits (from bit 2) of 1.0f, r10 is added as an integer, then * r11 + r12.
 * 0xAE00, 0xB300, 0xB880 write one attribute of every output vertex: r3 + the vertex's u16 offset is the source quad,
 *   r4 the first place to write, r5 the stride, r6 the parts, r7 the offsets, r8 the count, r9 the scale, r10 the bias.
 *   0xAE00 copies floats, 0xB300 makes half floats, 0xB880 packs 11:11:10 bits. (0xB080 shorts and 0xB600 bytes were
 *   never seen: they stay with the lifted code.) */
#pragma once
#include "../hand8.h"
#define PK_LIFTED(a) c2_lifted(ctx, jobmod_2e6aac472eee_eC2C0_rc_spu_func_0000##a)
void jobmod_2e6aac472eee_eC2C0_rc_spu_func_0000A7C0(spu_context*); void jobmod_2e6aac472eee_eC2C0_rc_spu_func_0000AE00(spu_context*);
void jobmod_2e6aac472eee_eC2C0_rc_spu_func_0000B300(spu_context*); void jobmod_2e6aac472eee_eC2C0_rc_spu_func_0000B880(spu_context*);
#define R(i) (ctx->gpr[i]._u32[0])
#define RV(i) _mm_loadu_si128((const __m128i*)&ctx->gpr[i])
D4_INL int pk_odd(__m128i f) { return _mm_movemask_epi8(_mm_cmpgt_epi32(_mm_and_si128(f, _mm_set1_epi32(0x7FFFFFFF)), _mm_set1_epi32(0x7F7FFFFF))); }

static void nat_hand_2e6a_unpack(spu_context* ctx)
{
    uint8_t* ls = ctx->ls;
    if (!R(5)) return;
    const uint32_t n = (R(5) + 7) & ~7u, dst = R(4) & SPU_LS_MASK, src = R(3) & SPU_LS_MASK;
    const uint32_t b[4] = { R(6), R(7), R(8), R(9) }, total = b[0] + b[1] + b[2] + b[3];
    const __m128i add = RV(10);
    if (ctx->gpr[5]._u32[1] != R(5) || n < 16 || n > 8192 || (dst & 15) || (b[0] | b[1] | b[2] | b[3]) > 31 || b[0] > 21 || b[1] > 21 || b[2] > 21 || b[3] > 21
        || b[0] + b[1] + b[2] > 80 || dst + n * 16 > SPU_LS_SIZE || src + (n + 8) * total / 8 + 64 > SPU_LS_SIZE
        || _mm_movemask_epi8(_mm_cmpgt_epi32(_mm_add_epi32(add, _mm_set1_epi32(0x3F800000)), _mm_set1_epi32(0x7EFFFFFF)))
        || pk_odd(RV(11)) || pk_odd(RV(12))) { PK_LIFTED(A7C0); return; }
    const __m256i adds = _mm256_broadcastsi128_si256(_mm_add_epi32(add, _mm_set1_epi32(0x3F800000)));
    const __m256 scale = _mm256_castsi256_ps(_mm256_broadcastsi128_si256(RV(11))), bias = _mm256_castsi256_ps(_mm256_broadcastsi128_si256(RV(12)));
    const __m256i right = _mm256_broadcastsi128_si256(_mm_setr_epi32(32 - b[0], 32 - b[1], 32 - b[2], 32 - b[3]));
    /* where the fields of the eight vertices of a round start: the same every round, a round is whole bytes */
    SPU_ALIGN16 uint8_t pick[8][16]; SPU_ALIGN16 uint32_t left[8][4]; uint32_t at[8];
    for (uint32_t v = 0; v < 8; v++) {
        uint32_t bit = v * total & 7; at[v] = v * total >> 3;
        for (uint32_t c = 0; c < 4; c++) {
            for (uint32_t k = 0; k < 4; k++) pick[v][c * 4 + k] = (uint8_t)((bit >> 3) + 3 - k);
            left[v][c] = bit & 7; bit += b[c];
        }
    }
    const uint8_t* s = ls + src; uint8_t* d = ls + dst;
    for (uint32_t i = 0; i < n; i += 8, s += total, d += 128)
        for (uint32_t v = 0; v < 8; v += 2) {
            __m256i x = _mm256_inserti128_si256(_mm256_castsi128_si256(_mm_loadu_si128((const __m128i*)(s + at[v]))), _mm_loadu_si128((const __m128i*)(s + at[v + 1])), 1);
            x = _mm256_shuffle_epi8(x, _mm256_loadu_si256((const __m256i*)pick[v]));
            x = _mm256_srlv_epi32(_mm256_sllv_epi32(x, _mm256_loadu_si256((const __m256i*)left[v])), right);
            x = _mm256_add_epi32(_mm256_slli_epi32(x, 2), adds);
            h8_wq2(d + v * 16, d + v * 16 + 16, _mm256_castps_si256(_mm256_fmadd_ps(_mm256_castsi256_ps(x), scale, bias)));
        }
    for (int i = 0; i < 4; i++) ctx->gpr[3]._u32[i] += (ctx->gpr[6]._u32[i] + ctx->gpr[7]._u32[i] + ctx->gpr[8]._u32[i] + ctx->gpr[9]._u32[i]) * (n / 8 + 1);
}

/* what every writer needs: nothing unusual in the arguments, all inside local store */
D4_INL int pk_plain(spu_context* ctx, uint32_t bytes, uint32_t unit)
{
    const uint32_t src = R(3) & SPU_LS_MASK, dst = R(4) & SPU_LS_MASK, idx = R(7) & SPU_LS_MASK, n = R(8), stride = R(5);
    return !(src & 15) && !(idx & 1) && n <= 8192 && stride - 4u <= 252u && !((stride | dst) & (unit - 1)) && bytes <= 16 && bytes <= stride && dst + n * stride + 16 <= SPU_LS_SIZE && idx + n * 2 <= SPU_LS_SIZE;
}
static __attribute__((noinline)) int pk_reach_far(const uint8_t* idx, uint32_t n, uint32_t room)      /* the largest offset in the list */
{
    __m128i m = _mm_setzero_si128(); const __m128i sw = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14); uint32_t i = 0;
    for (; i + 8 <= n; i += 8) m = _mm_max_epu16(m, _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(idx + i * 2)), sw));
    for (; i < n; i++) m = _mm_max_epu16(m, _mm_cvtsi32_si128((int)d4_r16(idx + i * 2)));
    m = _mm_minpos_epu16(_mm_xor_si128(m, _mm_set1_epi16(-1)));
    return (0xFFFFu - ((uint32_t)_mm_cvtsi128_si32(m) & 0xFFFFu)) + 16 <= room;
}
D4_INL int pk_reach(spu_context* ctx)       /* every source quad inside local store */
{
    const uint32_t src = R(3) & SPU_LS_MASK;
    return src + 65536 + 16 <= SPU_LS_SIZE || pk_reach_far(ctx->ls + (R(7) & SPU_LS_MASK), R(8), SPU_LS_SIZE - src);
}
#define PK_SRC(i) (src + (d4_r16(idx + (i) * 2) & 0xFFF0u))

static void nat_hand_2e6a_floats(spu_context* ctx)
{
    const uint32_t parts = R(6);
    if (!pk_plain(ctx, parts * 4, 4) || parts - 1u > 3u || !pk_reach(ctx)) { PK_LIFTED(AE00); return; }
    const uint8_t *src = ctx->ls + (R(3) & SPU_LS_MASK), *idx = ctx->ls + (R(7) & SPU_LS_MASK);
    uint8_t* d = ctx->ls + (R(4) & SPU_LS_MASK); const uint32_t n = R(8), stride = R(5);
    if (parts == 3) for (uint32_t i = 0; i < n; i++, d += stride) {
        const uint8_t* s = PK_SRC(i); uint64_t a; uint32_t b; memcpy(&a, s, 8); memcpy(&b, s + 8, 4); memcpy(d, &a, 8); memcpy(d + 8, &b, 4);
    }
    else if (parts == 4) for (uint32_t i = 0; i < n; i++, d += stride) _mm_storeu_si128((__m128i*)d, _mm_loadu_si128((const __m128i*)PK_SRC(i)));
    else if (parts == 2) for (uint32_t i = 0; i < n; i++, d += stride) memcpy(d, PK_SRC(i), 8);
    else for (uint32_t i = 0; i < n; i++, d += stride) memcpy(d, PK_SRC(i), 4);
}

/* source * scale + bias of the next two vertices */
D4_INL __m256 pk_two(const uint8_t* src, const uint8_t* idx, uint32_t i, uint32_t last, __m256 scale, __m256 bias)
{
    return _mm256_fmadd_ps(h8_finq(h8_rq2(PK_SRC(i), PK_SRC(i < last ? i + 1 : i))), scale, bias);
}

static void nat_hand_2e6a_halves(spu_context* ctx)
{
    const uint32_t parts = R(6);
    if (!pk_plain(ctx, parts * 2, 2) || parts - 2u > 2u || !pk_reach(ctx) || pk_odd(RV(9)) || pk_odd(RV(10))) { PK_LIFTED(B300); return; }
    const uint8_t *src = ctx->ls + (R(3) & SPU_LS_MASK), *idx = ctx->ls + (R(7) & SPU_LS_MASK);
    uint8_t* d = ctx->ls + (R(4) & SPU_LS_MASK); const uint32_t n = R(8), stride = R(5);
    const __m256 scale = _mm256_castsi256_ps(_mm256_broadcastsi128_si256(RV(9))), bias = _mm256_castsi256_ps(_mm256_broadcastsi128_si256(RV(10)));
    for (uint32_t i = 0; i < n; i += 2, d += 2 * stride) {
        const __m256i b = _mm256_castps_si256(pk_two(src, idx, i, n - 1, scale, bias)), top = _mm256_and_si256(b, H8_I(0x78000000));
        __m256i h = _mm256_or_si256(_mm256_and_si256(_mm256_srli_epi32(b, 16), H8_I(0xC000)), _mm256_and_si256(_mm256_srli_epi32(b, 13), H8_I(0x3FFF)));
        h = _mm256_blendv_epi8(h, H8_I(0x7BFF), _mm256_cmpgt_epi32(top, H8_I(0x40000000)));      /* too large (the sign goes too) */
        h = _mm256_andnot_si256(_mm256_cmpgt_epi32(H8_I(0x38000000), top), h);                    /* too small */
        h = _mm256_shuffle_epi8(h, _mm256_broadcastsi128_si256(_mm_setr_epi8(1, 0, 5, 4, 9, 8, 13, 12, -1, -1, -1, -1, -1, -1, -1, -1)));
        const uint64_t u = (uint64_t)_mm_cvtsi128_si64(_mm256_castsi256_si128(h)), v = (uint64_t)_mm_cvtsi128_si64(_mm256_extracti128_si256(h, 1));
        if (parts == 4) { memcpy(d, &u, 8); if (i + 1 < n) memcpy(d + stride, &v, 8); }
        else if (parts == 3) { memcpy(d, &u, 6); if (i + 1 < n) memcpy(d + stride, &v, 6); }
        else { memcpy(d, &u, 4); if (i + 1 < n) memcpy(d + stride, &v, 4); }
    }
}

static void nat_hand_2e6a_packed(spu_context* ctx)
{
    const uint8_t* ls = ctx->ls;
    if (!R(8)) return;
    if (!pk_plain(ctx, 4, 4) || !pk_reach(ctx) || pk_odd(RV(9)) || pk_odd(RV(10))) { PK_LIFTED(B880); return; }
    const uint8_t *src = ls + (R(3) & SPU_LS_MASK), *idx = ls + (R(7) & SPU_LS_MASK);
    uint8_t* d = ctx->ls + (R(4) & SPU_LS_MASK); const uint32_t n = R(8), stride = R(5);
    const __m128 unit = _mm_castsi128_ps(d4_rq(ls + 0x10710));
    const __m128 s4 = _mm_mul_ps(unit, _mm_castsi128_ps(RV(9))), b4 = _mm_fmadd_ps(_mm_castsi128_ps(RV(10)), unit, _mm_castsi128_ps(d4_rq(ls + 0x10720)));
    if (pk_odd(_mm_castps_si128(s4)) || pk_odd(_mm_castps_si128(b4))) { PK_LIFTED(B880); return; }
    const __m256 scale = _mm256_set_m128(s4, s4), bias = _mm256_set_m128(b4, b4), big = H8_S(2147483648.0f);
    const __m256i down = _mm256_broadcastsi128_si256(_mm_setr_epi32(21, 21, 22, 32)), up = _mm256_broadcastsi128_si256(_mm_setr_epi32(0, 11, 22, 0));
    for (uint32_t i = 0; i < n; i += 2, d += 2 * stride) {
        __m256i q = h8_int(_mm256_mul_ps(pk_two(src, idx, i, n - 1, scale, bias), big));
        q = _mm256_sllv_epi32(_mm256_srlv_epi32(q, down), up);
        const __m128i x = _mm256_castsi256_si128(q), y = _mm256_extracti128_si256(q, 1);
        const __m128i h = _mm_or_si128(_mm_unpacklo_epi32(x, y), _mm_unpackhi_epi32(x, y));       /* x|z of both, y of both */
        const uint64_t w = (uint64_t)_mm_cvtsi128_si64(_mm_or_si128(h, _mm_unpackhi_epi64(h, h)));
        const uint32_t u = __builtin_bswap32((uint32_t)w), v = __builtin_bswap32((uint32_t)(w >> 32));
        memcpy(d, &u, 4); if (i + 1 < n) memcpy(d + stride, &v, 4);
    }
}
#undef R
#undef RV
