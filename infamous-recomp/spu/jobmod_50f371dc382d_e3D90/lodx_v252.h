/* v252 FADE=1 (default off): LOD cross-fade, cull-job side (world-cull job jobmod_50f371dc382d).
 * The job is a stream interpreter: distance-tested records either run their detail subtree inline (op 3), push it on the
 * work stack at LS 0x8370 (ops 4, C) or push the detail OR the stand-in (ops 5, D). Entries are 20 bytes at
 * 0x8374 + n*20 (r92, r93, r94, r14 = geometry word, u16 program, u8 mode) with the current transform (LS r1+0xA0, 64
 * bytes) copied to 0xA180 + n*64; popping one runs it with that transform, and every draw it makes uploads the
 * transform rows unchanged to the VP constants (FADEPROBE run).
 * In the main view, for a record whose distance d lies in [tab * (1 - band), tab) (tab = its class switch distance):
 *   - the current transform is tagged (lane w of rows 0 and 1, always 0.0, := denormal 0x0005A000 | 1 << 8 | f8 with
 *     f = (tab - d) / (band * tab), the detail's share) while the record runs: so the detail it pushes, or (op 3) every
 *     draw of its inline subtree, carries the tag;
 *   - ops 5 / D also push their stand-in (tag type 2, same f): the renderer draws the two with complementary dithers.
 * The tag comes off when the stream pointer passes the record (or the op 3 subtree): lodx252_step at the job's op
 * dispatch (0x4DF8, lifted and native). State lives in SPU registers the job never uses: r127 = {end, saved w0, saved
 * w1, -}, r125 = {pending stand-in: count before the record + 1, r14, prog | mode << 16, tag}. Nested records inside a
 * tagged one keep the outer tag (one level). Beyond tab nothing changes, so the cost is the stand-ins inside the band. */
#ifndef LODX_V252
#define LODX_V252
#include <math.h>
#include <time.h>
static int   l252_on = -1, l252_mincls = 3;
static float l252_band = 0.15f;
#ifdef LODX233_OWNER
volatile long g_l252_st[4];   /* tags: inline (op 3), pushed detail, stand-ins pushed, stand-ins refused */
#else
extern volatile long g_l252_st[4];
#endif
#define L252_INC(x) __atomic_fetch_add(&(x), 1, __ATOMIC_RELAXED)
static void l252_report(void)
{
    static volatile long s_next;
    const long now = (long)(clock() / CLOCKS_PER_SEC);
    long nx = s_next;
    if (now < nx || !__atomic_compare_exchange_n(&s_next, &nx, now + 5, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return;
    fprintf(stderr, "[FADE] cull job 5 s: %ld inline subtrees, %ld pushed details tagged, %ld stand-ins added, %ld refused\n",
            g_l252_st[0], g_l252_st[1], g_l252_st[2], g_l252_st[3]);
    g_l252_st[0] = g_l252_st[1] = g_l252_st[2] = g_l252_st[3] = 0;
}
static void l252_init(void)
{
    const char* e = getenv("FADE");
    const char* b = getenv("FADE_BAND");
    const char* c = getenv("FADE_MINCLS");
    float bv = b ? (float)atof(b) : 0.15f;
    if (!(bv > 0.01f && bv < 0.9f)) bv = 0.15f;
    l252_band = bv;
    l252_mincls = c ? atoi(c) : 3;
    l252_on = (e && *e == '1');
    if (l252_on) fprintf(stderr, "[FADE] v252 cull job: fade band %.2f of the switch distance, classes >= %d\n", l252_band, l252_mincls);
}
/* The tag: transform row 3 lane w (1.0, the homogeneous 1 of the translation row) becomes 1.0 + code ulps,
 * code = type << 7 | q (q = 1..127 the detail share). A composed matrix (this x a plain affine local, either order)
 * keeps that lane exactly, so the tag survives into the draw's world matrix. The renderer reads it and puts 1.0 back. */
#define L252_ONE 0x3F800000u
static inline void l252_mark(spu_context* ctx, uint32_t m, int type, float f)
{
    int q = (int)(f * 126.f + 1.5f);
    if (q < 1) q = 1; if (q > 127) q = 127;
    spu_ls_write32(ctx, m + 60, L252_ONE + (((uint32_t)type & 1u) << 7 | (uint32_t)q));
}
static inline uint16_t l252_h(spu_context* ctx, uint32_t a) { return (uint16_t)(((uint32_t)ctx->ls[a & SPU_LS_MASK] << 8) | ctx->ls[(a + 1) & SPU_LS_MASK]); }
/* job entry: no tag, nothing pending */
static inline void lodx252_reset(spu_context* ctx)
{
    ctx->gpr[127]._u32[0] = 0; ctx->gpr[125]._u32[0] = 0;
}
static void lodx252_end(spu_context* ctx)
{
    const uint32_t m = ctx->gpr[1]._u32[0] + 0xA0u;
    spu_ls_write32(ctx, m + 60, L252_ONE);
    ctx->gpr[127]._u32[0] = 0;
    const uint32_t pend = ctx->gpr[125]._u32[0];
    if (!pend) return;
    ctx->gpr[125]._u32[0] = 0;
    const uint32_t n = spu_ls_read32(ctx, 0x8370);
    if (!(n == pend || n == pend - 1u) || n >= 380u) { L252_INC(g_l252_st[3]); return; }   /* not the stack state we expect */
    L252_INC(g_l252_st[2]);
    const uint32_t E = 0x8370u + n * 20u, M = 0xA180u + n * 64u;
    spu_ls_write32(ctx, E + 4, ctx->gpr[92]._u32[0]);
    spu_ls_write32(ctx, E + 8, ctx->gpr[93]._u32[0]);
    spu_ls_write32(ctx, E + 12, ctx->gpr[94]._u32[0]);
    spu_ls_write32(ctx, E + 16, ctx->gpr[125]._u32[1]);
    const uint32_t pm = ctx->gpr[125]._u32[2];
    ctx->ls[(E + 20) & SPU_LS_MASK] = (uint8_t)(pm >> 8); ctx->ls[(E + 21) & SPU_LS_MASK] = (uint8_t)pm;
    ctx->ls[(E + 22) & SPU_LS_MASK] = (uint8_t)(pm >> 16);
    for (uint32_t i = 0; i < 64; i += 4) spu_ls_write32(ctx, M + i, spu_ls_read32(ctx, m + i));
    float f; const uint32_t fw = ctx->gpr[125]._u32[3]; memcpy(&f, &fw, 4);
    l252_mark(ctx, M, 1, f);   /* type 1 = stand-in */
    spu_ls_write32(ctx, 0x8370, n + 1u);
}
/* op dispatch (0x4DF8): r82 = stream pointer */
static int l252_ops = -1;
static volatile long l252_oph[2][16];
static void l252_opprobe(spu_context* ctx, uint32_t r82)
{
    const uint32_t w = spu_ls_read32(ctx, ctx->gpr[1]._u32[0] + 0xA0u + 60u);
    const int tagged = (w - 0x3F800001u < 255u) && !ctx->gpr[127]._u32[0];
    const uint32_t op = ctx->ls[r82 & SPU_LS_MASK] & 15u;
    L252_INC(l252_oph[tagged][op]);
    if (op == 7 && tagged) {
        extern void rsx_fade_put(uint32_t key, uint32_t val);
        extern uint8_t* vm_base;
        const uint32_t dea = spu_ls_read32(ctx, r82 + 4) & ~3u;
        if (dea > 0x10000u && dea < 0xF0000000u) {
            for (uint32_t i = 0; i < 0x60; i += 4) { const uint8_t* b = vm_base + dea + i;
                rsx_fade_put((uint32_t)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3], 1u); }
            static volatile long s_dd;
            if (s_dd < 40) { s_dd++; fprintf(stderr, "[FADEMESH] desc %08X rec %08X %08X:", dea, spu_ls_read32(ctx, r82), spu_ls_read32(ctx, r82 + 4));
                for (uint32_t i = 0; i < 0x60; i += 4) { const uint8_t* b = vm_base + dea + i;
                    fprintf(stderr, " %08X", (uint32_t)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]); }
                fprintf(stderr, "\n"); }
        }
        static volatile long s_d7;
        if (s_d7 < 12) { s_d7++;
            const uint32_t st = spu_ls_read32(ctx, ctx->gpr[87]._u32[0] + 0x40);
            fprintf(stderr, "[FADEOPS] op7 rec %05X: %08X %08X | r93 %08X r94 %08X r92 %08X stride-word %08X r89 %05X\n", r82,
                    spu_ls_read32(ctx, r82), spu_ls_read32(ctx, r82 + 4), ctx->gpr[93]._u32[0], ctx->gpr[94]._u32[0],
                    ctx->gpr[92]._u32[0], st, ctx->gpr[89]._u32[0]);
            extern uint8_t* vm_base;
            const uint32_t eas[2] = { ctx->gpr[92]._u32[0] & ~15u, ctx->gpr[93]._u32[0] & ~15u };
            for (int k = 0; k < 2; k++) {
                fprintf(stderr, "[FADEOPS]   %s %08X:", k ? "r93" : "r92", eas[k]);
                for (uint32_t i = 0; i < 0x180; i += 4) {
                    const uint8_t* b = vm_base + eas[k] + i; uint32_t v = (uint32_t)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3];
                    float f; memcpy(&f, &v, 4);
                    if ((i & 15) == 0) fprintf(stderr, " |");
                    if ((v & 0x7F800000u) && fabsf(f) < 1e6f && fabsf(f) > 1e-6f) fprintf(stderr, " %.4g", f); else fprintf(stderr, " %08X", v);
                }
                fprintf(stderr, "\n");
            } }
    }
    static volatile long s_next;
    const long now = (long)(clock() / CLOCKS_PER_SEC);
    long nx = s_next;
    if (now < nx || !__atomic_compare_exchange_n(&s_next, &nx, now + 5, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return;
    fprintf(stderr, "[FADEOPS] op: all / under a popped tag:");
    for (int i = 0; i < 16; i++) { fprintf(stderr, " %X:%ld/%ld", i, l252_oph[0][i] + l252_oph[1][i], l252_oph[1][i]); l252_oph[0][i] = l252_oph[1][i] = 0; }
    fprintf(stderr, "\n");
}
static inline void lodx252_step(spu_context* ctx, uint32_t r82)
{
    if (__builtin_expect(l252_ops != 0, 0)) {
        if (l252_ops < 0) { const char* e = getenv("FADEOPS"); l252_ops = (e && *e == '1'); }
        if (l252_ops) l252_opprobe(ctx, r82);
    }
    const uint32_t e = ctx->gpr[127]._u32[0];
    if (__builtin_expect(e == 0, 1) || r82 < e) return;
    lodx252_end(ctx);
}
/* distance-test entry (lodx233_test): kind 0..4 = op 3, 4, 5, C, D; r = record; d2 = squared distance as the job
 * computes it; tab = the switch distance the job will use */
static void lodx252_test(spu_context* ctx, int kind, uint32_t r, float d2, float tab)
{
    if (ctx->gpr[127]._u32[0]) return;                       /* inside a tagged record: keep the outer tag */
    if (!(tab > 0.f) || d2 >= tab * tab) return;
    const float inner = tab * (1.f - l252_band);
    if (d2 < inner * inner) return;
    float f = (tab - sqrtf(d2)) / (tab * l252_band);
    if (f < 0.f) f = 0.f; if (f > 1.f) f = 1.f;
    const uint32_t m = ctx->gpr[1]._u32[0] + 0xA0u;
    if (((spu_ls_read32(ctx, m + 12) | spu_ls_read32(ctx, m + 28) | spu_ls_read32(ctx, m + 44)) & 0x7FFFFFFFu) != 0
        || spu_ls_read32(ctx, m + 60) != L252_ONE) return;   /* not a plain affine transform */
    uint32_t end = r + 1u;
    if (kind == 0) { const uint32_t sk = l252_h(ctx, r + 8); if (sk < 24u) return; end = r + sk; }
    uint32_t sprog = 0, sr14 = 0;
    if (kind == 2) { sprog = l252_h(ctx, r + 0x14); sr14 = spu_ls_read32(ctx, r + 0x10); }
    else if (kind == 4) { sprog = l252_h(ctx, r + 0x18); sr14 = spu_ls_read32(ctx, r + 0x14); }
    l252_mark(ctx, m, 0, f);   /* type 0 = detail */
    ctx->gpr[127]._u32[0] = end;
    L252_INC(g_l252_st[kind == 0 ? 0 : 1]);
    l252_report();
    if (sprog) {
        ctx->gpr[125]._u32[0] = spu_ls_read32(ctx, 0x8370) + 1u;
        ctx->gpr[125]._u32[1] = sr14;
        ctx->gpr[125]._u32[2] = sprog | ((ctx->gpr[90]._u32[0] & 0xFFu) << 16);
        memcpy(&ctx->gpr[125]._u32[3], &f, 4);
    }
}
/* FADEPUT=1 probe: at the job's put-list DMA (0x7258), count tag-valued words in the data it sends */
static void lodx252_putprobe(spu_context* ctx)
{
    static int s_on = -1; if (s_on < 0) { const char* e = getenv("FADEPUT"); s_on = (e && *e == '1'); }
    if (!s_on) return;
    static volatile long s_put[5]; static volatile long s_next;
    const uint32_t lsa = ctx->gpr[7]._u32[0], la = ctx->gpr[17]._u32[0], lsz = ctx->gpr[5]._u32[0];
    uint32_t off = 0; long tags = 0, ones = 0, words = 0;
    for (uint32_t i = 0; i + 8 <= lsz && i < 2048; i += 8) {
        const uint32_t sz = spu_ls_read32(ctx, la + i) & 0x7FFFu;
        for (uint32_t k = 0; k + 4 <= sz; k += 4) {
            const uint32_t v = spu_ls_read32(ctx, lsa + off + k);
            if (v == 0x3F800000u) ones++; else if (v - 0x3F800001u < 255u) tags++;
            words++;
        }
        off = (off + sz + 15u) & ~15u;
    }
    L252_INC(s_put[0]); __atomic_fetch_add(&s_put[1], words, __ATOMIC_RELAXED);
    __atomic_fetch_add(&s_put[2], ones, __ATOMIC_RELAXED); __atomic_fetch_add(&s_put[3], tags, __ATOMIC_RELAXED);
    { static volatile long s_le; if (s_le < 40) { s_le++;
        fprintf(stderr, "[FADEPUT] list lsa %05X n %u:", lsa, lsz / 8);
        for (uint32_t i = 0; i + 8 <= lsz && i < 64; i += 8) fprintf(stderr, " %08X/%X", spu_ls_read32(ctx, la + i + 4), spu_ls_read32(ctx, la + i) & 0x7FFF);
        fprintf(stderr, "\n"); } }
    static volatile long s_dump = 0;
    if (tags && s_dump < 6) { s_dump++;
        fprintf(stderr, "[FADEPUT] lsa %05X list %05X/%u, first elem %08X %08X:", lsa, la, lsz, spu_ls_read32(ctx, la), spu_ls_read32(ctx, la + 4));
        for (uint32_t k = 0; k < 128; k += 4) fprintf(stderr, " %08X", spu_ls_read32(ctx, lsa + k));
        fprintf(stderr, "\n"); }
    const long now = (long)(clock() / CLOCKS_PER_SEC);
    long nx = s_next;
    if (now < nx || !__atomic_compare_exchange_n(&s_next, &nx, now + 5, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return;
    fprintf(stderr, "[FADEPUT] 5 s: %ld put-lists, %ld words, %ld words = 1.0, %ld tag words\n", s_put[0], s_put[1], s_put[2], s_put[3]);
    s_put[0] = s_put[1] = s_put[2] = s_put[3] = 0;
}
#endif
