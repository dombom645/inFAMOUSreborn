/* local: shared pieces for the hand-written 8-wide job code (on top of d466_loop.h's d4_* helpers).
 * The SPU's 1/x and 1/sqrt(x) estimates only depend on the mantissa (and the exponent's parity): tables hold start and
 * slope for one exponent, the exponent is put back with an integer add. Odd inputs go to the scalar helpers. */
#pragma once
#include "jobmod_d46637430ef9_e5BB8/d466_loop.h"

typedef struct { SPU_ALIGN16 float rcp0[32], rcp1[32], rsq0[64], rsq1[64]; } h8_tables;
static h8_tables s_h8; static volatile int s_h8_ready;
static __attribute__((noinline, cold)) void h8_init(void)   /* same values whoever runs it: two threads at once is fine */
{
    for (uint32_t i = 0; i < 32; i++) {
        const uint32_t est = 126u << 23 | (spu_frest_fraction_lut[i] & 0x7FFFFFu);
        s_h8.rcp0[i] = d4_f(est & 0xFFFFFC00u); s_h8.rcp1[i] = d4_mul(d4_flt((int32_t)(est & 0x3FFu)), d4_f((126u - 13) << 23));
    }
    for (uint32_t i = 0; i < 64; i++) {
        const uint32_t est = 127u << 23 | (spu_frsqest_fraction_lut[i] & 0x7FFFFFu);
        s_h8.rsq0[i] = d4_f(est & 0xFFFFFC00u); s_h8.rsq1[i] = d4_mul(d4_flt((int32_t)(est & 0x3FFu)), d4_f((127u - 13) << 23));
    }
    __asm__ __volatile__("" ::: "memory");
    s_h8_ready = 1;
}

#define H8_S(f) _mm256_set1_ps(f)
#define H8_I(i) _mm256_set1_epi32((int)(i))
#define H8_BSWAP _mm256_broadcastsi128_si256(D4_BSWAP)
D4_INL __m256 h8_finq(__m256i x) { return _mm256_castsi256_ps(_mm256_min_epi32(_mm256_min_epu32(x, H8_I(0xFF7FFFFFu)), H8_I(0x7F7FFFFF))); }
D4_INL __m256i h8_rq2(const uint8_t* lo, const uint8_t* hi)   /* two quads, words in host order */
{
    return _mm256_shuffle_epi8(_mm256_inserti128_si256(_mm256_castsi128_si256(_mm_loadu_si128((const __m128i*)lo)), _mm_loadu_si128((const __m128i*)hi), 1), H8_BSWAP);
}
D4_INL void h8_wq2(uint8_t* lo, uint8_t* hi, __m256i v)
{
    v = _mm256_shuffle_epi8(v, H8_BSWAP);
    _mm_storeu_si128((__m128i*)lo, _mm256_castsi256_si128(v)); _mm_storeu_si128((__m128i*)hi, _mm256_extracti128_si256(v, 1));
}
/* rows <-> columns inside each half */
D4_INL void h8_transpose(__m256* a, __m256* b, __m256* c, __m256* d)
{
    const __m256 t0 = _mm256_unpacklo_ps(*a, *b), t1 = _mm256_unpacklo_ps(*c, *d), t2 = _mm256_unpackhi_ps(*a, *b), t3 = _mm256_unpackhi_ps(*c, *d);
    *a = _mm256_shuffle_ps(t0, t1, 0x44); *b = _mm256_shuffle_ps(t0, t1, 0xEE); *c = _mm256_shuffle_ps(t2, t3, 0x44); *d = _mm256_shuffle_ps(t2, t3, 0xEE);
}
/* frest + fi: the interpolated estimate of 1/x, before the Newton step */
static __attribute__((noinline, cold)) __m256 h8_rcp_est_slow(__m256 x)
{
    float a[8]; _mm256_storeu_ps(a, x);
    for (int i = 0; i < 8; i++) a[i] = d4_rcp_est(a[i]);
    return _mm256_loadu_ps(a);
}
D4_INL __m256 h8_rcp_est(__m256 x)
{
    const __m256i b = _mm256_castps_si256(x), e = _mm256_and_si256(_mm256_srli_epi32(b, 23), H8_I(255));
    if (__builtin_expect(_mm256_movemask_epi8(_mm256_or_si256(_mm256_cmpgt_epi32(H8_I(1), e), _mm256_cmpgt_epi32(e, H8_I(239)))), 0))
        return h8_rcp_est_slow(x);
    const __m256i i = _mm256_and_si256(_mm256_srli_epi32(b, 18), H8_I(31));
    const __m256 y = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_and_si256(b, H8_I(0x7FFFF))), H8_S(1.0f / 524288.0f));
    const __m256 f = _mm256_fnmadd_ps(_mm256_i32gather_ps(s_h8.rcp1, i, 4), y, _mm256_i32gather_ps(s_h8.rcp0, i, 4));
    const __m256i rb = _mm256_add_epi32(_mm256_castps_si256(f), _mm256_slli_epi32(_mm256_sub_epi32(H8_I(127), e), 23));
    return _mm256_castsi256_ps(_mm256_or_si256(rb, _mm256_and_si256(b, H8_I(0x80000000u))));
}
/* frsqest + fi: the interpolated estimate of 1/sqrt(x) */
D4_INL float d4_rsqrt_est(float x)
{
    const uint32_t b = d4_u(x), ex = b >> 23 & 0xFFu;
    return d4_fi(b, (ex == 0 ? 0xFFu : 190u - (ex + 1) / 2) << 23 | (spu_frsqest_fraction_lut[b >> 18 & 0x3F] & 0x7FFFFFu));
}
static __attribute__((noinline, cold)) __m256 h8_rsqrt_est_slow(__m256 x)
{
    float a[8]; _mm256_storeu_ps(a, x);
    for (int i = 0; i < 8; i++) a[i] = d4_rsqrt_est(a[i]);
    return _mm256_loadu_ps(a);
}
D4_INL __m256 h8_rsqrt_est(__m256 x)   /* x >= 0 */
{
    const __m256i b = _mm256_castps_si256(x), e = _mm256_srli_epi32(b, 23);
    if (__builtin_expect(_mm256_movemask_epi8(_mm256_or_si256(_mm256_cmpgt_epi32(H8_I(1), e), _mm256_cmpgt_epi32(e, H8_I(254)))), 0))
        return h8_rsqrt_est_slow(x);
    const __m256i i = _mm256_and_si256(_mm256_srli_epi32(b, 18), H8_I(63));
    const __m256 y = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_and_si256(b, H8_I(0x7FFFF))), H8_S(1.0f / 524288.0f));
    const __m256 f = _mm256_fnmadd_ps(_mm256_i32gather_ps(s_h8.rsq1, i, 4), y, _mm256_i32gather_ps(s_h8.rsq0, i, 4));
    const __m256i k = _mm256_srli_epi32(_mm256_add_epi32(e, H8_I(1)), 1);
    return _mm256_castsi256_ps(_mm256_add_epi32(_mm256_castps_si256(f), _mm256_slli_epi32(_mm256_sub_epi32(H8_I(63), k), 23)));
}
/* float -> int as cflts: truncate, clamp to the int range */
D4_INL __m256i h8_int(__m256 f)
{
    return _mm256_xor_si256(_mm256_cvttps_epi32(f), _mm256_castps_si256(_mm256_cmp_ps(f, H8_S(2147483648.0f), _CMP_GE_OQ)));
}
