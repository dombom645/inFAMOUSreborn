/* local: natives for jobmod_54e4b59fdaf0 (w0, the particle workload): the contact solver 0x4B38.
 * Hooked by ps3recomp/tools/spu_natives_apply.py; checked in game with SPU_NATIVE=2 (runtime/spu/spu_native.h).
 *
 * 0x4B38 is 88% of the w0 lane time while the main thread waits on w0 (PS3_PROF_SOLO, rail + powers). It runs 10
 * passes over n bodies (208-byte records); each pass tests every pair for AABB overlap, so its cost grows with n^2
 * and fights (more debris) make it much slower. natp_* (native_gen.h, spu_procgen.py from procgen_spec.py) are the
 * whole procedure and its pure callees, exact by construction. nat_54e4_4B38 (native_solver.h, mk_solver.py) is the
 * same code, except that each pass first finds the overlapping pairs with a sort along x (s54_build) and the pair
 * loop visits only those. Off with SPU_NATIVE_OFF=nat_54e4; SPU_HAND=0 runs the generated procedure (full loop).
 *
 * NATIVE 0x00004B38 nat_54e4_4B38 0x290
 */
#include "spu_native.h"
#include "native_gen.h"

static inline u128 s54_splat(uint32_t v) { u128 r; r._u32[0] = r._u32[1] = r._u32[2] = r._u32[3] = v; return r; }

#define S54_MAXN 2048            /* bodies; more -> the full loop */
#define S54_MAXP 65536           /* candidate pairs per pass; more -> the full loop */
#define S54_MINN 12              /* fewer bodies -> the full loop (cheaper than sorting) */
typedef struct {
    float lx[S54_MAXN], ly[S54_MAXN], lz[S54_MAXN], hx[S54_MAXN], hy[S54_MAXN], hz[S54_MAXN];
    uint16_t ord[S54_MAXN], tmp[S54_MAXN];
    uint32_t beg[S54_MAXN + 1], fil[S54_MAXN];
    uint32_t pr[S54_MAXP];
    uint16_t cj[S54_MAXP];
} s54_buf;
static SPU_THREAD_LOCAL s54_buf* s54_b;

static int s54_hand = -1;
static __attribute__((noinline, cold)) int s54_hand_init(void)
{
    const char* e = getenv("SPU_HAND"); s54_hand = e ? atoi(e) != 0 : 1;
    fprintf(stderr, "[NATIVE] 54e4 solver: candidate pairs %s\n", s54_hand ? "on" : "off (SPU_HAND=0, full loop)");
    return s54_hand;
}
/* statistics, racy (several lanes): passes, bodies, pairs the full loop tests, candidate pairs, full-loop passes */
static long s54_pass, s54_full, s54_maxn; static double s54_sumn, s54_all, s54_cand;
static __attribute__((noinline, cold)) void s54_stat(void)
{
    fprintf(stderr, "[NATIVE] 54e4 solver: %ld passes, %.1f bodies avg (max %ld), %.0f pair tests -> %.0f candidates per pass "
            "(%.2f%%), %ld passes on the full loop\n", s54_pass, s54_sumn / s54_pass, s54_maxn, s54_all / s54_pass,
            s54_cand / s54_pass, s54_all > 0 ? 100.0 * s54_cand / s54_all : 0.0, s54_full);
}

/* stable merge sort of ord[0..n) by lx (first pass of a call) */
static void s54_msort(s54_buf* B, int n)
{
    uint16_t* a = B->ord; uint16_t* t = B->tmp;
    for (int w = 1; w < n; w *= 2) {
        for (int lo = 0; lo < n; lo += 2 * w) {
            const int mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n;
            int i = lo, j = mid, k = lo;
            while (i < mid && j < hi) t[k++] = (B->lx[a[j]] < B->lx[a[i]]) ? a[j++] : a[i++];
            while (i < mid) t[k++] = a[i++];
            while (j < hi) t[k++] = a[j++];
        }
        uint16_t* s = a; a = t; t = s;
    }
    if (a != B->ord) memcpy(B->ord, a, (size_t)n * sizeof *a);
}

/* One pass's candidate pairs: every {i < j} whose boxes overlap on x, y and z by the 0x5B78 test (hi_j > lo_i and
 * hi_i > lo_j per axis, the same xfloat-clamped float compares), as lists cj[beg[i] .. beg[i+1]) of ascending j.
 * Superset of the pairs 0x5B78 accepts (it is the same test), so the solver loop stays exact. 0 = ready, 1 = use
 * the full loop. */
static int s54_build(spu_context* ctx, uint32_t base, int32_t n, int first, s54_buf** pB)
{
    if (__builtin_expect(s54_hand < 0, 0)) s54_hand_init();
    __atomic_add_fetch(&s54_pass, 1, __ATOMIC_RELAXED);
    if ((s54_pass & 0x7FF) == 0) s54_stat();
    if (!s54_hand || n < S54_MINN || n > S54_MAXN) { s54_full++; return 1; }
    s54_buf* B = s54_b;
    if (!B) { B = s54_b = (s54_buf*)malloc(sizeof *B); if (!B) return 1; }
    *pB = B;
    uint8_t* spu_rc_ls = ctx->ls; (void)spu_rc_ls;
    for (int k = 0; k < n; k++) {
        const uint32_t a = base + 208u * (uint32_t)k + 176u;
        float l[4], h[4];
        _mm_storeu_ps(l, spu__xfq(spu__fld(spu_ls_read128(ctx, a))));
        _mm_storeu_ps(h, spu__xfq(spu__fld(spu_ls_read128(ctx, a + 16u))));
        B->lx[k] = l[0]; B->ly[k] = l[1]; B->lz[k] = l[2];
        B->hx[k] = h[0]; B->hy[k] = h[1]; B->hz[k] = h[2];
    }
    /* order by lx: sorted from scratch on a call's first pass, then insertion sort (bodies move little per pass) */
    if (first) { for (int k = 0; k < n; k++) B->ord[k] = (uint16_t)k; s54_msort(B, n); }
    else for (int p = 1; p < n; p++) {
        const uint16_t v = B->ord[p]; const float key = B->lx[v]; int q = p;
        while (q > 0 && B->lx[B->ord[q - 1]] > key) { B->ord[q] = B->ord[q - 1]; q--; }
        B->ord[q] = v;
    }
    /* sweep along x: for a, every later b (lx_b >= lx_a) with hx_a > lx_b; then the other five compares */
    uint32_t np = 0;
    for (int p = 0; p < n; p++) {
        const int a = B->ord[p];
        const float lxa = B->lx[a], lya = B->ly[a], lza = B->lz[a], hxa = B->hx[a], hya = B->hy[a], hza = B->hz[a];
        for (int q = p + 1; q < n; q++) {
            const int b = B->ord[q];
            if (!(hxa > B->lx[b])) break;
            if (B->hx[b] > lxa && hya > B->ly[b] && B->hy[b] > lya && hza > B->lz[b] && B->hz[b] > lza) {
                if (np == S54_MAXP) { s54_full++; return 1; }
                B->pr[np++] = a < b ? ((uint32_t)a << 16 | (uint32_t)b) : ((uint32_t)b << 16 | (uint32_t)a);
            }
        }
    }
    /* lists by i, each in ascending j */
    memset(B->beg, 0, (size_t)(n + 1) * sizeof B->beg[0]);
    for (uint32_t k = 0; k < np; k++) B->beg[(B->pr[k] >> 16) + 1]++;
    for (int i = 0; i < n; i++) { B->beg[i + 1] += B->beg[i]; B->fil[i] = B->beg[i]; }
    for (uint32_t k = 0; k < np; k++) B->cj[B->fil[B->pr[k] >> 16]++] = (uint16_t)(B->pr[k] & 0xFFFF);
    for (int i = 0; i < n; i++)
        for (uint32_t p = B->beg[i] + 1; p < B->beg[i + 1]; p++) {
            const uint16_t v = B->cj[p]; uint32_t q = p;
            while (q > B->beg[i] && B->cj[q - 1] > v) { B->cj[q] = B->cj[q - 1]; q--; }
            B->cj[q] = v;
        }
    s54_sumn += n; if (n > s54_maxn) s54_maxn = n;
    s54_all += 0.5 * (double)n * (double)(n - 1); s54_cand += np;
    return 0;
}

#include "native_solver.h"
