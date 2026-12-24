/* spu_kspec.h -- local: value-specialised copies of hot lifted SPU functions (ps3recomp/tools/spu_kspec.py).
 *
 * Many hot SPU kernels take their shuffle / select masks and float constants in registers that the function only
 * READS (loaded once from the job's constant pool by the caller). As variables the lifted code must treat them as
 * unknown: every spu_shufb re-derives its pshufb index, blend mask and special-byte OR from the control, the masks
 * sit in spill slots (an x86 core has 16 vector registers, the SPU 128), and float operands are clamped on every use.
 *
 * spu_kspec.py, two passes:
 *   capture: each listed function logs, per read-only register, the first value seen and how many later calls
 *            differed ([KSPEC] lines, SPU_KSPEC_CAP below).
 *   apply:   each listed function gets a copy of its own body in which the registers that always held the same value
 *            are compile-time constants. At entry the registers are compared with those constants (one branch); on a
 *            match the copy runs, otherwise the original body. Same operations in the same order on the same values:
 *            the result is bit-identical by construction -- the compiler only folds the constant parts.
 *
 * SPU_KSPEC=0 at run time: always the original body (A/B). */
#ifndef SPU_KSPEC_H
#define SPU_KSPEC_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- apply ---- */
static int s_spu_ks_on = -1;
static __attribute__((noinline, cold)) int spu_ks_init(void)
{
    const char* e = getenv("SPU_KSPEC");
    s_spu_ks_on = (e && *e == '0') ? 0 : 1;
    fprintf(stderr, "[KSPEC] value-specialised SPU function copies %s (SPU_KSPEC=0 = off)\n", s_spu_ks_on ? "ON" : "off");
    return s_spu_ks_on;
}
static inline int spu_ks_on(void) { int v = s_spu_ks_on; return __builtin_expect(v >= 0, 1) ? v : spu_ks_init(); }
/* nonzero when the register differs from the constant */
#define SPU_KS_NE(r, lo, hi) (((r)._u64[0] ^ (uint64_t)(lo)) | ((r)._u64[1] ^ (uint64_t)(hi)))

/* ---- capture ---- */
#define SPU_KS_MAXR 64
typedef struct { long calls; int init; u128 first[SPU_KS_MAXR]; long miss[SPU_KS_MAXR]; long next; } spu_ks_cap_t;
static __attribute__((noinline)) void spu_ks_cap(spu_ks_cap_t* s, const char* name, const u128* v, const unsigned char* rn, int n)
{
    if (n > SPU_KS_MAXR) n = SPU_KS_MAXR;
    if (!__atomic_load_n(&s->init, __ATOMIC_ACQUIRE)) {
        int z = 0;
        if (__atomic_compare_exchange_n(&s->init, &z, 2, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            memcpy(s->first, v, (size_t)n * sizeof(u128)); s->next = 4096;
            __atomic_store_n(&s->init, 1, __ATOMIC_RELEASE);
        }
        return;
    }
    if (__atomic_load_n(&s->init, __ATOMIC_ACQUIRE) != 1) return;
    for (int i = 0; i < n; i++)
        if (memcmp(&v[i], &s->first[i], 16)) __atomic_add_fetch(&s->miss[i], 1, __ATOMIC_RELAXED);
    const long c = __atomic_add_fetch(&s->calls, 1, __ATOMIC_RELAXED);
    if (c != s->next) return;
    s->next = c < (1L << 20) ? c * 4 : c + (1L << 22);
    char line[8192]; int k = snprintf(line, sizeof line, "[KSPEC] %s calls=%ld", name, c);
    for (int i = 0; i < n && k < (int)sizeof line - 64; i++)
        k += snprintf(line + k, sizeof line - k, " r%u=%016llX:%016llX/%ld", rn[i],
                      (unsigned long long)s->first[i]._u64[0], (unsigned long long)s->first[i]._u64[1], s->miss[i]);
    fprintf(stderr, "%s\n", line);
}
#define SPU_KSPEC_CAP(NAME, VALS, RN, N) do { static spu_ks_cap_t _ks; spu_ks_cap(&_ks, (NAME), (VALS), (RN), (N)); } while (0)
#endif
