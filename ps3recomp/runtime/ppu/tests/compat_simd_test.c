/* compat_simd.h against the real instructions, bit for bit. Needs a CPU with AVX2 and FMA.
 *   clang -O2 -mavx2 -mfma -mbmi -DTABLE=real_ops -x c -c compat_simd_ops.h -o real.o
 *   clang -O2 -msse4.1 -include ../compat_simd.h [-DSPU_USE_DISPATCH_MT] -DTABLE=emu_ops -x c -c compat_simd_ops.h -o emu.o
 *   clang -O2 [-DSPU_USE_DISPATCH_MT] compat_simd_test.c real.o emu.o && a.exe <rounds>
 * With SPU_USE_DISPATCH_MT only MXCSR = toward zero + flush is tested, without it also to nearest. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xmmintrin.h>
extern const struct op { const char* n; void (*f)(const unsigned (*)[8], void*); } real_ops[], emu_ops[];
static unsigned long long s = 88172645463325252ull;
static unsigned rnd(void) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return (unsigned)(s >> 16); }
static unsigned pick(int kind)
{
    static const unsigned odd[] = { 0, 0x80000000u, 0x3F800000u, 0xBF800000u, 0x7F7FFFFFu, 0xFF7FFFFFu, 0x00800000u, 0x3F800001u, 0x3F7FFFFFu, 0x4B800000u, 0x4B800001u, 0x4F000000u, 0xCF000000u, 0x33800000u, 0xB3800000u, 0x34000000u };
    if (kind == 0) return rnd() % 9 ? (rnd() & 0x807FFFFFu) | (100u + rnd() % 56u) << 23 : odd[rnd() & 15];      /* ordinary sizes */
    if (kind == 1) return (rnd() & 0x80000000u) | (120u + rnd() % 14u) << 23 | (rnd() & 0x7FF000u);              /* few bits: many exact and halfway sums */
    unsigned u = rnd(); return (u & 0x7F800000u) == 0x7F800000u ? u ^ 0x40000000u : (u & 0x7F800000u) ? u : u & 0x80000000u;   /* all sizes; no NaN, Inf, denormal */
}
int main(int c, char** v)
{
    const int N = c > 1 ? atoi(v[1]) : 300000; int bad = 0, ops = 0;
#ifdef SPU_USE_DISPATCH_MT
    const unsigned modes[] = { 0xFFC0u };
#else
    const unsigned modes[] = { 0x1F80u, 0xFFC0u };
#endif
    for (int k = 0; real_ops[k].n; k++, ops++) for (unsigned m = 0; m < sizeof modes / sizeof *modes; m++) {
        long d = 0, den = 0; unsigned in[6][8];
        for (int i = 0; i < N; i++) {
            const int kind = i % 3;
            for (int a = 0; a < 3; a++) for (int j = 0; j < 8; j++) in[a][j] = pick(kind);
            if (kind == 1 && (i & 4)) for (int j = 0; j < 8; j++) { union { float f; unsigned u; } p, q; p.u = in[0][j]; q.u = in[1][j]; p.f *= q.f; in[2][j] = (p.u ^ 0x80000000u) + (rnd() & 3); }   /* near cancellation */
            if (kind == 0 && (i & 4)) for (int j = 0; j < 8; j++) in[2][j] = (in[2][j] & 0x80000000u) | (((in[0][j] >> 23 & 255) + (in[1][j] >> 23 & 255) - 127 - 24 + rnd() % 50) & 127) << 23 | (rnd() & 1 ? 0 : rnd() & 0x7FFFFF);   /* a third number at the edge of the product */
            if (kind == 0 && !(i & 4)) for (int j = 0; j < 8; j++) {   /* (1 + n)(1 - n) of half a step of the third number: a hair beside the middle between two floats */
                const unsigned n = 1 + rnd() % 40u, e = 110u + rnd() % 30u; union { float f; unsigned u; } p, q, r; p.u = 0x3F800000u + n; q.f = 1.0f - (float)n * 0x1p-23f; r.u = e << 23; q.f *= r.f;
                in[0][j] = p.u ^ (rnd() & 0x80000000u); in[1][j] = q.u; in[2][j] = (rnd() & 0x807FFFFFu) | (e + 24u) << 23; }
            for (int j = 0; j < 8; j++) { in[3][j] = rnd() & 1 ? in[0][j] : in[1][j]; in[4][j] = rnd() % 40u; in[5][j] = rnd() & 1 ? ~in[4][j] : 0; }
            unsigned A[8] = { 0 }, B[8] = { 0 };
            _mm_setcsr(modes[m]); real_ops[k].f((const unsigned (*)[8])in, A); emu_ops[k].f((const unsigned (*)[8])in, B); _mm_setcsr(0x1F80);
            if (!memcmp(A, B, 32)) continue;
            int only = !memcmp(real_ops[k].n, "f", 1);   /* fused, to nearest: the one known difference is a denormal result */
            for (int j = 0; j < 8; j++) if (A[j] != B[j] && ((A[j] & 0x7F800000u) || (B[j] & 0x7F000000u))) only = 0;
            if (only) { den++; continue; }
            if (d++ < 2) printf("%s mode %X in %08X %08X %08X real %08X emu %08X\n", real_ops[k].n, modes[m], in[0][0], in[1][0], in[2][0], A[0], B[0]);
        }
        if (d || den) printf("%-8s mode %04X: %ld of %d differ, %ld in the denormal range\n", real_ops[k].n, modes[m], d, N, den);
        bad += d != 0;
    }
    printf("%d operations, %d values each and mode: %d wrong\n", ops, N, bad); return bad != 0;
}
