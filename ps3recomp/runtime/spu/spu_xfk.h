/* v200 SPU_XFK: float ops whose operands are known to come straight from another float op of the same basic block
 * (tools: spu_xfk.py) skip the xfloat operand clamp for those operands. A float-op result is finite unless it
 * overflowed, so the clamp is a no-op for it in every case except an overflow to +-Inf (never seen in the job code;
 * on the SPU the result would saturate). m = bit i set -> clamp operand i (as before). -DSPU_XFK_EXACT clamps all. */
#ifndef SPU_XFK_H
#define SPU_XFK_H
/* #define SPU_XFK_CHECK 1 */   /* local: check build -- every skipped clamp tests that the clamp really was a no-op */
#if defined(SPU_XFK_EXACT)
#  define SPU__XFKC(m, i, v) spu__xfq(v)
#elif defined(SPU_XFK_CHECK)
#  include <stdio.h>
static int s_spu_xfk_bad;
static __attribute__((noinline)) void spu__xfk_report(int line, __m128 v) {
    if (s_spu_xfk_bad++ < 20) {
        uint32_t w[4]; memcpy(w, &v, 16);
        fprintf(stderr, "[XFKCHK] line %d non-finite operand with the clamp skipped: %08X %08X %08X %08X  mxcsr %04X\n", line, w[0], w[1], w[2], w[3], _mm_getcsr());
    }
}
static inline __attribute__((always_inline)) __m128 spu__xfk_chk(__m128 v, int line) {
    if (__builtin_expect(_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(_mm_castps_si128(spu__xfq(v)), _mm_castps_si128(v)))) != 15, 0)) spu__xfk_report(line, v);
    return v;
}
static inline __attribute__((always_inline)) __m128 spu__xfkc(int c, __m128 v, int line) { return c ? spu__xfq(v) : spu__xfk_chk(v, line); }
#  define SPU__XFKC(m, i, v) spu__xfkc(((m) >> (i)) & 1, (v), __LINE__)
#else
/* local: a call, not a ?: -- the choice folds away after inlining either way, but a ?: in the lifted function adds a
 * PGO counter there, so every mask change used to change the function's profile hash and drop its profile. */
static inline __attribute__((always_inline)) __m128 spu__xfkc(int c, __m128 v) { return c ? spu__xfq(v) : v; }
#  define SPU__XFKC(m, i, v) spu__xfkc(((m) >> (i)) & 1, (v))
#endif
#define spu_fa_k(a, b, m)      spu__fst(_mm_add_ps(SPU__XFKC(m, 0, spu__fld(a)), SPU__XFKC(m, 1, spu__fld(b))))
#define spu_fs_k(a, b, m)      spu__fst(_mm_sub_ps(SPU__XFKC(m, 0, spu__fld(a)), SPU__XFKC(m, 1, spu__fld(b))))
#define spu_fm_k(a, b, m)      spu__fst(_mm_mul_ps(SPU__XFKC(m, 0, spu__fld(a)), SPU__XFKC(m, 1, spu__fld(b))))
#define spu_fma_k(a, b, c, m)  spu__fst(_mm_fmadd_ps (SPU__XFKC(m, 0, spu__fld(a)), SPU__XFKC(m, 1, spu__fld(b)), SPU__XFKC(m, 2, spu__fld(c))))
#define spu_fms_k(a, b, c, m)  spu__fst(_mm_fmsub_ps (SPU__XFKC(m, 0, spu__fld(a)), SPU__XFKC(m, 1, spu__fld(b)), SPU__XFKC(m, 2, spu__fld(c))))
#define spu_fnms_k(a, b, c, m) spu__fst(_mm_fnmadd_ps(SPU__XFKC(m, 0, spu__fld(a)), SPU__XFKC(m, 1, spu__fld(b)), SPU__XFKC(m, 2, spu__fld(c))))
/* local: compares too (tools/spu_finite_mg.py) */
#define spu_fcgt_k(a, b, m)    spu__fst(_mm_cmpgt_ps(SPU__XFKC(m, 0, spu__fld(a)), SPU__XFKC(m, 1, spu__fld(b))))
#define spu_fceq_k(a, b, m)    spu__fst(_mm_cmpeq_ps(SPU__XFKC(m, 0, spu__fld(a)), SPU__XFKC(m, 1, spu__fld(b))))
#define spu_fcmgt_k(a, b, m)   spu__fst(_mm_cmpgt_ps(spu__v_fabs(SPU__XFKC(m, 0, spu__fld(a))), spu__v_fabs(SPU__XFKC(m, 1, spu__fld(b)))))
#define spu_fcmeq_k(a, b, m)   spu__fst(_mm_cmpeq_ps(spu__v_fabs(SPU__XFKC(m, 0, spu__fld(a))), spu__v_fabs(SPU__XFKC(m, 1, spu__fld(b)))))
#endif
