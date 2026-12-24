/* local: float ops with a per-operand choice of the extended-range clamp, for code that tools/spu_finite.py
 * rewrote. Bit m of the last argument = clamp operand m (as spu_fa / spu_fm ... always do); a clear bit means the
 * pass proved that operand finite, where spu__xfq would return it unchanged. Same instructions otherwise. */
#pragma once
#include "spu_helpers.h"
#include "spu_helpers_vec.h"

#include "spu_xfk.h"
#if defined(SPU_XFK_CHECK) && !defined(SPU_XFK_EXACT)
static inline __attribute__((always_inline)) __m128 spu__xfqm(__m128 v, int c) { return c ? spu__xfq(v) : spu__xfk_chk(v, -1); }   /* line -1: a native */
#else
static inline __attribute__((always_inline)) __m128 spu__xfqm(__m128 v, int c) { return c ? spu__xfq(v) : v; }
#endif
#define SPU__FL(a, m, k) spu__xfqm(spu__fld(a), (m) & (1 << (k)))
static inline __attribute__((always_inline)) u128 spu_fa_n(u128 a, u128 b, int m) { return spu__fst(_mm_add_ps(SPU__FL(a, m, 0), SPU__FL(b, m, 1))); }
static inline __attribute__((always_inline)) u128 spu_fs_n(u128 a, u128 b, int m) { return spu__fst(_mm_sub_ps(SPU__FL(a, m, 0), SPU__FL(b, m, 1))); }
static inline __attribute__((always_inline)) u128 spu_fm_n(u128 a, u128 b, int m) { return spu__fst(_mm_mul_ps(SPU__FL(a, m, 0), SPU__FL(b, m, 1))); }
static inline __attribute__((always_inline)) u128 spu_fma_n(u128 a, u128 b, u128 c, int m)  { return spu__fst(_mm_fmadd_ps (SPU__FL(a, m, 0), SPU__FL(b, m, 1), SPU__FL(c, m, 2))); }
static inline __attribute__((always_inline)) u128 spu_fms_n(u128 a, u128 b, u128 c, int m)  { return spu__fst(_mm_fmsub_ps (SPU__FL(a, m, 0), SPU__FL(b, m, 1), SPU__FL(c, m, 2))); }
static inline __attribute__((always_inline)) u128 spu_fnms_n(u128 a, u128 b, u128 c, int m) { return spu__fst(_mm_fnmadd_ps(SPU__FL(a, m, 0), SPU__FL(b, m, 1), SPU__FL(c, m, 2))); }
static inline __attribute__((always_inline)) u128 spu_fcgt_n(u128 a, u128 b, int m)  { return spu__fst(_mm_cmpgt_ps(SPU__FL(a, m, 0), SPU__FL(b, m, 1))); }
static inline __attribute__((always_inline)) u128 spu_fceq_n(u128 a, u128 b, int m)  { return spu__fst(_mm_cmpeq_ps(SPU__FL(a, m, 0), SPU__FL(b, m, 1))); }
static inline __attribute__((always_inline)) __m128 spu__fabsq(__m128 v) { return _mm_and_ps(v, _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF))); }
static inline __attribute__((always_inline)) u128 spu_fcmgt_n(u128 a, u128 b, int m) { return spu__fst(_mm_cmpgt_ps(spu__fabsq(SPU__FL(a, m, 0)), spu__fabsq(SPU__FL(b, m, 1)))); }
static inline __attribute__((always_inline)) u128 spu_fcmeq_n(u128 a, u128 b, int m) { return spu__fst(_mm_cmpeq_ps(spu__fabsq(SPU__FL(a, m, 0)), spu__fabsq(SPU__FL(b, m, 1)))); }

/* the splat fast path of frest / frsqest now lives in spu__v_frest / spu__v_frsqest (spu_helpers_vec.h) */
#define spu_frest_s   spu__v_frest
#define spu_frsqest_s spu__v_frsqest
