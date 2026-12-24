/* v233 (props pop-in): per-class / per-kind LOD distance scale + LOD statistics for the world-cull job
 * jobmod_50f371dc382d (included from lodx_v231.h; hooks = one line at the top of the 5 distance-test functions).
 *
 * RE (v233B, job disassembly): the program-stream opcodes that compare an object distance against params+0x48[cls]
 * (near iff tab[cls]^2 > dx^2 + dy^2 + (w*dz)^2, w = params+0x64, world = M(sp+0xA0) * local, cam = params+0x00):
 *   op 3 (12 B) test 0x66F0: int16 x,y,z *4 at +2/+4/+6, skip16 at +8   -> NEAR-ONLY inline block   (hard cull)
 *   op 4 (16 B) test 0x67F8: int16 pos, len16 +8, ptr +0xC                -> NEAR-ONLY sub-program   (hard cull)
 *   op 5 (24 B) test 0x6358: int16 pos, near len16 +8 ptr +0xC, far ptr +0x10 len16 +0x14 -> near/far swap
 *   op 6        = op 5 gated by a bit of the 128-bit mask params+0x10
 *   op C (20 B) test 0x6530: len16 +2, ptr +4, float x,y,z +8/+0xC/+0x10 -> NEAR-ONLY sub-program   (hard cull)
 *   op D (28 B) test 0x61A8: near len16 +2 ptr +4, float pos +8.., far ptr +0x14 len16 +0x18 -> near/far swap
 *   op E        = op D gated by the params+0x10 mask
 * A swap whose far len is 0 is a hard cull too (object vanishes). There is NO fade/dither parameter anywhere in
 * these paths: the compare is binary, so pop-in is the original behaviour (not a recomp bug).
 *
 * Env (all default off):
 *   LOD_STATS=1                print [LODST] every ~5 s: per op / class evaluations, near, far stand-in, culled,
 *                              and for far results the ratio d / tab_base histogram (how many objects a scale s
 *                              would turn near). Main view (planes > 8) and other views (shadows) separately.
 *   LOD_JOB_CLASS_SCALES=<set>[|<set>...]   <set> = "s0,s1,s2,s3,s4,s5[:c0,c1,c2,c3,c4,c5]"
 *                              s = scale of the swap distance (op 5/D with a far program), c = scale of the
 *                              hard-cull distance (op 3/4/C and op 5/D with an empty far program); without ':' c = s.
 *                              Multiplies whatever arrives in params (LOD_CLASS_SCALE table scale / LOD_JOB_SCALE).
 *                              Several sets: set = sets[g_ab_phase % nsets] (PS3_AB phases; phase 0 = set 0).
 *                              Optional per-set "@m,o" suffix = view factors (main, other views) for that set.
 *   LOD_JOB_VIEW_SCALES=m,o     extra factor for the main view (planes > 8) / the other views (shadow maps), e.g. 1,0.67
 *                              keeps the shadow views at the original distances while the main view is scaled.
 *                              F5 / LOD_CLASS_CTL '0' = all scales 1.
 */
#ifndef LODX_V233
#define LODX_V233
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern volatile int g_ab_phase;
/* v235A: rsx_d3d12_backend.c LOD_CLASS_SCALES active set (-1 = none); defined here so the link never depends on the backend */
#ifdef LODX233_OWNER
volatile int g_lodx_ab_set = -1;
#else
extern volatile int g_lodx_ab_set;
#endif
#define LODX233_MAXSETS 8
#include "lodx_v252.h"   /* v252 FADE */
/* enum before the globals (sizes) */
enum { L233_EVAL, L233_NEAR, L233_FAR, L233_CULL, L233_B0, L233_NB = 7, L233_NF = L233_B0 + L233_NB };
/* ONE copy of the state for both TUs (spu_recomp.c defines LODX233_OWNER; the _rc twin and the plain lifted file
 * can both run parts of the same job -- v233B b120 had per-TU statics: job entry and tests disagreed). */
#ifdef LODX233_OWNER
#define L233_G
#else
#define L233_G extern
#endif
L233_G volatile uint32_t g_wk_grp_off[4], g_wk_grp_on[4];   /* test: MEMCMD grp, detail bits of city blocks forced off / on */
L233_G volatile long  g_l233_init;     /* 0 = not yet, 1 = inert, 2 = active, 3 = initialising */
L233_G int   g_l233_stats, g_l233_nsets;
L233_G float g_l233_sc[LODX233_MAXSETS][2][7];   /* [set][0 swap / 1 cull][class] */
L233_G float g_l233_sv[LODX233_MAXSETS][2];      /* [set][view] per-set view factor ("@m,o") */
L233_G int   g_l233_ident[LODX233_MAXSETS];      /* v235A: set is all-1 (hook returns at once) */
L233_G float g_l233_view[2];                     /* extra factor: [0] main view, [1] other views (shadows) */
/* per-SPU-context job state (keyed by ctx, not TLS: a context may resume on another host thread) */
typedef struct { void* volatile ctx; uint32_t params; float base[7]; } L233Cx;
#define L233_NCX 128
L233_G L233Cx g_l233_cx[L233_NCX];
/* stats: [kind 0..4 = op 3,4,5,C,D][view 0 main / 1 other][class 0..6][field] */
L233_G volatile long g_l233_st[5][2][7][L233_NF];
L233_G volatile long g_l233_jobs[2];
L233_G volatile long g_l233_next;
/* v253 LOD_HYST: per-object switch margin. An object that was detailed last time switches away only past
 * tab * (1 + margin); one that was not switches in at tab. State per object = world point of the tested record
 * (+ op kind, class, view), in a lossy hash table of u64 {key 40 | last-flip tick 8 | tick 15 | near 1}; entries older than 2 s are dead. */
#define L253_N (1u << 17)
L233_G float g_l253_hyst;                 /* margin fraction, 0 = off */
L233_G int   g_l253_stats;
L233_G volatile uint64_t* g_l253_tab;
L233_G volatile long g_l253_tick;         /* 0.1 s ticks, set at job entry */
L233_G volatile long g_l253_st[7];        /* tests, known, flips to far, flips to near, held by the margin, table full, flip-backs < 2 s */
L233_G volatile long g_l253_next;
#define s_l233_init g_l233_init
#define s_l233_stats g_l233_stats
#define s_l233_nsets g_l233_nsets
#define s_l233_sc g_l233_sc
#define s_l233_st g_l233_st
#define s_l233_jobs g_l233_jobs
#define s_l233_next g_l233_next
#if defined(__clang__) || defined(__GNUC__)
#define L233_INC(x) __atomic_fetch_add(&(x), 1, __ATOMIC_RELAXED)
#else
#define L233_INC(x) ((x)++)
#endif

static void lodx233_parse_set(const char* s, float out[2][7], float vf[2])
{
    for (int k = 0; k < 2; k++) for (int c = 0; c < 7; c++) out[k][c] = 1.f;
    vf[0] = vf[1] = 1.f;
    int k = 0, c = 0; const char* p = s;
    { const char* at = s; while (*at && *at != '|' && *at != '@') at++;
      if (*at == '@') { char* e; float a = (float)strtod(at + 1, &e); if (a > 0.05f && a < 50.f) vf[0] = a;
          if (*e == ',') { float b = (float)strtod(e + 1, NULL); if (b > 0.05f && b < 50.f) vf[1] = b; } } }
    while (*p && *p != '|' && *p != '@' && k < 2) {
        char* e; float v = (float)strtod(p, &e);
        if (e == p) { p++; continue; }
        if (c < 6 && v > 0.05f && v < 50.f) out[k][c] = v;
        c++; p = e;
        if (*p == ',') p++;
        else if (*p == ':') { p++; k = 1; c = 0; }
    }
    if (k == 0) for (int i = 0; i < 6; i++) out[1][i] = out[0][i];
}

static L233Cx* l233_cx(spu_context* ctx, int create)
{
    unsigned h = (unsigned)(((uintptr_t)ctx >> 6) * 2654435761u) & (L233_NCX - 1);
    for (unsigned i = 0; i < L233_NCX; i++) {
        L233Cx* e = &g_l233_cx[(h + i) & (L233_NCX - 1)];
        void* c = e->ctx;
        if (c == (void*)ctx) return e;
        if (!c) {
            if (!create) return NULL;
#if defined(__clang__) || defined(__GNUC__)
            void* z = NULL;
            if (__atomic_compare_exchange_n((void**)&e->ctx, &z, (void*)ctx, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return e;
            if (z == (void*)ctx) return e;
#else
            e->ctx = ctx; return e;
#endif
        }
    }
    return NULL;
}
static void lodx233_init_body(void);
static void lodx233_init(void)
{
#if defined(__clang__) || defined(__GNUC__)
    long z = 0;
    if (!__atomic_compare_exchange_n(&g_l233_init, &z, 3, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;   /* other thread inits */
#endif
    lodx233_init_body();
}
static void lodx233_init_body(void)
{
    const char* st = getenv("LOD_STATS");
    s_l233_stats = (st && *st && *st != '0');
    const char* e = getenv("LOD_JOB_CLASS_SCALES");
    s_l233_nsets = 0;
    if (e && *e) {
        const char* p = e;
        while (*p && s_l233_nsets < LODX233_MAXSETS) {
            lodx233_parse_set(p, s_l233_sc[s_l233_nsets], g_l233_sv[s_l233_nsets]);
            fprintf(stderr, "[LODX233] set %d view %.2f,%.2f swap %.2f %.2f %.2f %.2f %.2f %.2f | cull %.2f %.2f %.2f %.2f %.2f %.2f\n",
                    s_l233_nsets, g_l233_sv[s_l233_nsets][0], g_l233_sv[s_l233_nsets][1], s_l233_sc[s_l233_nsets][0][0], s_l233_sc[s_l233_nsets][0][1], s_l233_sc[s_l233_nsets][0][2],
                    s_l233_sc[s_l233_nsets][0][3], s_l233_sc[s_l233_nsets][0][4], s_l233_sc[s_l233_nsets][0][5],
                    s_l233_sc[s_l233_nsets][1][0], s_l233_sc[s_l233_nsets][1][1], s_l233_sc[s_l233_nsets][1][2],
                    s_l233_sc[s_l233_nsets][1][3], s_l233_sc[s_l233_nsets][1][4], s_l233_sc[s_l233_nsets][1][5]);
            s_l233_nsets++;
            while (*p && *p != '|') p++;
            if (*p == '|') p++;
        }
    }
    fprintf(stderr, "[LODX233] v233B per-class job LOD: LOD_JOB_CLASS_SCALES sets=%d (phase-cycled when > 1), LOD_STATS=%d\n",
            s_l233_nsets, s_l233_stats);
    { const char* v = getenv("LOD_JOB_VIEW_SCALES");   /* "main,other" extra factor, default 1,1 */
      g_l233_view[0] = g_l233_view[1] = 1.f;
      if (v && *v) { char* e; float a = (float)strtod(v, &e); if (a > 0.05f && a < 50.f) g_l233_view[0] = a;
          if (*e == ',') { float b = (float)strtod(e + 1, NULL); if (b > 0.05f && b < 50.f) g_l233_view[1] = b; } }
      if (g_l233_view[0] != 1.f || g_l233_view[1] != 1.f) fprintf(stderr, "[LODX233] view factors main %.2f other %.2f (LOD_JOB_VIEW_SCALES)\n", g_l233_view[0], g_l233_view[1]); }
    for (int s = 0; s < LODX233_MAXSETS; s++) {   /* v235A identity sets */
        int id = g_l233_view[0] == 1.f && g_l233_view[1] == 1.f;
        if (s < s_l233_nsets) {
            if (g_l233_sv[s][0] != 1.f || g_l233_sv[s][1] != 1.f) id = 0;
            for (int k = 0; k < 2; k++) for (int c = 0; c < 7; c++) if (s_l233_sc[s][k][c] != 1.f) id = 0;
        }
        g_l233_ident[s] = id;
    }
    { const char* h = getenv("LOD_HYST"); const char* hs = getenv("LOD_HYST_STATS");   /* v253 */
      float hv = h && *h ? (float)atof(h) : 0.10f;
      if (!(hv > 0.f)) hv = 0.f; if (hv > 1.f) hv = 1.f;
      g_l253_stats = hs && *hs == '1';
      if (hv > 0.f || g_l253_stats) {
          g_l253_tab = (volatile uint64_t*)calloc(L253_N, sizeof(uint64_t));
          if (!g_l253_tab) hv = 0.f, g_l253_stats = 0;
      }
      g_l253_hyst = hv;
      { extern volatile float* volatile g_pad_live_hyst; g_pad_live_hyst = (volatile float*)&g_l253_hyst; }   /* local: MEMCMD hyst */
      fprintf(stderr, "[LODHYST] v253 LOD switch margin %.0f%% (LOD_HYST=%s)%s\n", hv * 100.f, h ? h : "default",
              g_l253_stats ? ", stats every 5 s" : ""); }
    { const char* fe = getenv("FADE"); const int fade = fe && *fe == '1';   /* v252: the fade needs the per-test hook */
      g_l233_init = (s_l233_stats || s_l233_nsets || g_l233_view[0] != 1.f || g_l233_view[1] != 1.f || fade || g_l253_tab) ? 2 : 1; }
}

/* job entry (from lodx_v231_apply, after the v231 scaling): remember this job's (fresh-DMA) base table */
static void lodx233_job(spu_context* ctx, uint32_t p)
{
    if (s_l233_init == 0) lodx233_init();
    lodx252_reset(ctx);   /* v252: no fade tag / pending stand-in carried into a new job */
    if (s_l233_init != 2) return;
    L233Cx* e = l233_cx(ctx, 1);
    if (!e) return;
    e->params = p;
    for (int i = 0; i < 7; i++) { uint32_t w = spu_ls_read32(ctx, p + 0x48 + 4u * i); memcpy(&e->base[i], &w, 4); }
    if (s_l233_stats) L233_INC(s_l233_jobs[spu_ls_read32(ctx, p + 0x20) > 8 ? 0 : 1]);
    if (g_l253_tab) g_l253_tick = (long)(clock() / (CLOCKS_PER_SEC / 10));
}

/* v253: the effective switch distance for this object; records its new state */
static inline uint64_t l253_mix(uint64_t x) { x ^= x >> 31; x *= 0x9E3779B97F4A7C15ull; x ^= x >> 29; x *= 0xBF58476D1CE4E5B9ull; return x ^ (x >> 32); }
static float l253_apply(int kind, int view, int cls, const float t[3], float d2, float tab)
{
    uint32_t a, b, c; memcpy(&a, &t[0], 4); memcpy(&b, &t[1], 4); memcpy(&c, &t[2], 4);
    const uint64_t h = l253_mix(((uint64_t)a << 32 | b) ^ l253_mix((uint64_t)c << 8 | (uint64_t)(kind * 16 + cls * 2 + view)));
    uint64_t key = h >> 24; if (!key) key = 1;
    const uint32_t now = (uint32_t)g_l253_tick & 0x7FFFu;
    volatile uint64_t* T = g_l253_tab;
    uint32_t j0 = (uint32_t)h & (L253_N - 1u), slot = 0xFFFFFFFFu;
    int known = 0, prev = 0; uint32_t lf = 0, had = 0;
    for (uint32_t i = 0; i < 16; i++) {
        const uint32_t j = (j0 + i) & (L253_N - 1u);
        const uint64_t e = T[j];
        const int dead = e == 0 || ((now - (uint32_t)(e >> 1)) & 0x7FFFu) > 20u;
        if (e && (e >> 24) == key) { slot = j; if (!dead) { known = 1; prev = (int)(e & 1u); lf = (uint32_t)(e >> 16) & 0xFFu; had = 1; } break; }
        if (dead && slot == 0xFFFFFFFFu) slot = j;
    }
    const float te = (known && prev) ? tab * (1.f + g_l253_hyst) : tab;
    const int nearv = te * te > d2;
    const int flip = known && prev != nearv;
    const uint32_t lfn = flip ? (now & 0xFFu) | 0u : (had ? lf : ((now - 100u) & 0xFFu));   /* no flip yet = long ago */
    if (slot != 0xFFFFFFFFu) T[slot] = key << 24 | (uint64_t)lfn << 16 | (uint64_t)now << 1 | (uint64_t)nearv;
    if (g_l253_stats) {
        L233_INC(g_l253_st[0]);
        if (known) { L233_INC(g_l253_st[1]); if (flip) { L233_INC(g_l253_st[nearv ? 3 : 2]); if (((now - lf) & 0xFFu) < 20u) L233_INC(g_l253_st[6]); } }
        if (nearv && !(tab * tab > d2)) L233_INC(g_l253_st[4]);
        if (slot == 0xFFFFFFFFu) L233_INC(g_l253_st[5]);
        const long nowl = g_l253_tick; long nx = g_l253_next;
        if (nowl >= nx && __atomic_compare_exchange_n(&g_l253_next, &nx, nowl + 50, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED) && nx) {
            fprintf(stderr, "[LODHYST] 5 s: %ld tests, %ld known, flips %ld to far / %ld to near, %ld flip back within 2 s, %ld held by the margin, %ld table full\n",
                    g_l253_st[0], g_l253_st[1], g_l253_st[2], g_l253_st[3], g_l253_st[6], g_l253_st[4], g_l253_st[5]);
            for (int i = 0; i < 7; i++) g_l253_st[i] = 0;
        }
    }
    return te;
}

static inline float l233_f(spu_context* ctx, uint32_t a) { uint32_t w = spu_ls_read32(ctx, a); float f; memcpy(&f, &w, 4); return f; }
static inline int l233_h(spu_context* ctx, uint32_t a) { return (int)(((uint32_t)ctx->ls[a & SPU_LS_MASK] << 8) | ctx->ls[(a + 1) & SPU_LS_MASK]); }

static void lodx233_print(void)
{
    static const char kn[5] = { '3', '4', '5', 'C', 'D' };
    long jm = s_l233_jobs[0], jo = s_l233_jobs[1];
    float tabc[7] = { 0 };
    for (int i = 0; i < L233_NCX; i++) if (g_l233_cx[i].ctx) { memcpy(tabc, g_l233_cx[i].base, sizeof tabc); break; }
    fprintf(stderr, "[LODST] window jobs main %ld other %ld phase %d (fields: eval near far(stand-in) cull | far d/tab bins <1.25 <1.5 <2 <2.5 <3 <4 >=4)\n",
            jm, jo, g_ab_phase);
    for (int v = 0; v < 2; v++)
        for (int k = 0; k < 5; k++)
            for (int c = 0; c < 7; c++) {
                volatile long* s = s_l233_st[k][v][c];
                if (!s[L233_EVAL]) continue;
                fprintf(stderr, "[LODST] %s op%c c%d tab %.0f: %ld %ld %ld %ld | %ld %ld %ld %ld %ld %ld %ld\n",
                        v ? "oth " : "main", kn[k], c, tabc[c], s[L233_EVAL], s[L233_NEAR], s[L233_FAR], s[L233_CULL],
                        s[L233_B0], s[L233_B0 + 1], s[L233_B0 + 2], s[L233_B0 + 3], s[L233_B0 + 4], s[L233_B0 + 5], s[L233_B0 + 6]);
            }
    memset((void*)s_l233_st, 0, sizeof s_l233_st);
    s_l233_jobs[0] = s_l233_jobs[1] = 0;
}

/* distance test entry: kind 0..4 = op 3,4,5,C,D; r82 = record */
static void lodx233_test(spu_context* ctx, int kind)
{
    if (s_l233_init != 2) return;
    int set = 0;   /* v235A: follow the LOD_CLASS_SCALES rotation when active, else PS3_AB phases */
    if (s_l233_nsets > 1) { const int a = g_lodx_ab_set; set = (int)((unsigned)(a >= 0 ? a : g_ab_phase) % (unsigned)s_l233_nsets); }
    if (l252_on < 0) l252_init();   /* v252 (per translation unit) */
    if (!s_l233_stats && g_l233_ident[set] && !l252_on && !g_l253_tab) return;
    const uint32_t r = ctx->gpr[82]._u32[0], p = ctx->gpr[87]._u32[0];
    L233Cx* e = l233_cx(ctx, 0);
    if (!e || p != e->params) return;            /* not the params block we captured: leave untouched */
    const float* s_l233_base = e->base;
    const int cls = ctx->ls[(r + 1) & SPU_LS_MASK];
    if (cls >= 7) return;
    { /* v252 FADEPROBE=1 (probe only): dump the last emitted list entry + its 64-byte transform, then mark the
       * transform's nonzero floats (low 3 mantissa bits = 101b) so the renderer can look for it in VP constants. */
      static int s_fp = -1; if (s_fp < 0) { const char* q = getenv("FADEPROBE"); s_fp = (q && *q == '1'); }
      if (s_fp) {
          const uint32_t n = spu_ls_read32(ctx, 0x8370), b91 = ctx->gpr[91]._u32[0];
          if (n > 0 && n < 400) {
              const uint32_t ea = b91 + (n - 1) * 20u, ma = b91 + 0x1E10u + (n - 1) * 64u;
              static volatile long s_pn = 0;
              if (s_pn < 24) { s_pn++;
                  fprintf(stderr, "[FADEPROBE] k%d c%d n%u b91 %05X rec %05X:", kind, cls, n, b91, r);
                  for (int i = 0; i < 24; i++) fprintf(stderr, "%s%02X", (i & 3) ? "" : " ", ctx->ls[(r + i) & SPU_LS_MASK]);
                  fprintf(stderr, " | ent");
                  for (int i = 0; i < 24; i++) fprintf(stderr, "%s%02X", (i & 3) ? "" : " ", ctx->ls[(ea + i) & SPU_LS_MASK]);
                  fprintf(stderr, " | m");
                  for (int i = 0; i < 16; i++) fprintf(stderr, " %.3f", l233_f(ctx, ma + 4u * i));
                  fprintf(stderr, "\n");
              }
              for (int i = 0; i < 16; i++) { uint32_t w = spu_ls_read32(ctx, ma + 4u * i);
                  if (w & 0x7F800000u) spu_ls_write32(ctx, ma + 4u * i, (w & ~7u) | 5u); }
          }
      } }
    int cull;   /* no far program */
    if (kind == 2) cull = l233_h(ctx, r + 0x14) == 0;
    else if (kind == 4) cull = l233_h(ctx, r + 0x18) == 0;
    else cull = 1;
    const int view = spu_ls_read32(ctx, p + 0x20) > 8 ? 0 : 1;
    float sc = 1.f;
    if (!g_lodx_f5_off) {
        if (s_l233_nsets) {
            sc = s_l233_sc[set][cull][cls] * g_l233_sv[set][view];
        }
        sc *= g_l233_view[view];
    }
    const float tab = s_l233_base[cls] * sc;
    { uint32_t w; memcpy(&w, &tab, 4); spu_ls_write32(ctx, p + 0x48 + 4u * cls, w); }
    const int fade_here = l252_on && view == 0 && cls >= l252_mincls && !g_lodx_f5_off;   /* v252 */
    const int hyst_here = g_l253_tab && !g_lodx_f5_off;   /* v253 */
    if (!s_l233_stats && !fade_here && !hyst_here) return;
    /* replicate the job's distance (0x4030 transform + 0x6400.. compare) */
    float lx, ly, lz;
    if (kind == 3 || kind == 4) { lx = l233_f(ctx, r + 8); ly = l233_f(ctx, r + 12); lz = l233_f(ctx, r + 16); }
    else { lx = (float)(int16_t)l233_h(ctx, r + 2) * 4.f; ly = (float)(int16_t)l233_h(ctx, r + 4) * 4.f; lz = (float)(int16_t)l233_h(ctx, r + 6) * 4.f; }
    const uint32_t m = ctx->gpr[1]._u32[0] + 0xA0;
    float d[3], t[3];
    for (int i = 0; i < 3; i++) {
        t[i] = lx * l233_f(ctx, m + 4u * i) + ly * l233_f(ctx, m + 16 + 4u * i) + lz * l233_f(ctx, m + 32 + 4u * i)
             + l233_f(ctx, m + 48 + 4u * i);
        d[i] = t[i] - l233_f(ctx, p + 4u * i);
    }
    d[2] *= l233_f(ctx, p + 0x64);
    const float d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
    if (hyst_here) {   /* v253: per-object margin -> the job compares against this object's distance */
        const float te = l253_apply(kind, view, cls, t, d2, tab);
        if (te != tab) { uint32_t w; memcpy(&w, &te, 4); spu_ls_write32(ctx, p + 0x48 + 4u * cls, w); }
    }
    if (fade_here) lodx252_test(ctx, kind, r, d2, tab);   /* v252 */
    if (!s_l233_stats) return;
    volatile long* s = s_l233_st[kind][view][cls];
    L233_INC(s[L233_EVAL]);
    if (tab * tab > d2) L233_INC(s[L233_NEAR]);
    else {
        L233_INC(s[cull ? L233_CULL : L233_FAR]);
        const float b = s_l233_base[cls];
        const float q = (b > 0.f) ? d2 / (b * b) : 1e9f;   /* (d / tab_base)^2 */
        int bin = q < 1.5625f ? 0 : q < 2.25f ? 1 : q < 4.f ? 2 : q < 6.25f ? 3 : q < 9.f ? 4 : q < 16.f ? 5 : 6;
        L233_INC(s[L233_B0 + bin]);
    }
    { long now = (long)(clock() / (CLOCKS_PER_SEC / 10));   /* 0.1 s ticks */
      long nx = s_l233_next;
      if (now >= nx) {
          if (nx == 0) { s_l233_next = now + 50; }
#if defined(__clang__) || defined(__GNUC__)
          else if (__atomic_compare_exchange_n(&s_l233_next, &nx, now + 50, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) lodx233_print();
#else
          else { s_l233_next = now + 50; lodx233_print(); }
#endif
      } }
}
#endif
