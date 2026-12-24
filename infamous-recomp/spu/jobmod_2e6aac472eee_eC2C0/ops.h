/* local: the commands of the character job (jobmod_2e6aac472eee, image 202), by hand. The list is run by cmds.h.
 *
 * A command is a run of u16, h0..; r3 = the job's state, r4 and r5 = the command's first 32 bytes. In the state (words):
 *   90 the job's data   A0 end of the stack of working memory   100 vertices, 104 of them drawn, 108 bytes a stream
 *   110 the triangles (4 x u16 each), 114 / 118 end and start in indices   150 / 160 skinning tables   250 streams so far
 *   260 + 4i a stream's place, 2A0 + i its number   2B0.. places by number   2D0 / 2D4 vertex formats   340 the vertices that
 *   are kept, 344 how many   C0..E0, 430, 440 the output buffer (two halves): D0 = the next free byte
 * Anything the recordings never showed goes to the lifted command before this one has written anything (C2_ODD). */
#pragma once
#include <stdio.h>
#include "pack.h"
#include "skin.h"
#include "cull.h"
#define R(i) (ctx->gpr[i]._u32[0])
#define RV(i) _mm_loadu_si128((const __m128i*)&ctx->gpr[i])
#define SETV(i, v) _mm_storeu_si128((__m128i*)&ctx->gpr[i], v)
#define C2_FN(a) jobmod_2e6aac472eee_eC2C0_rc_spu_func_0000##a
void C2_FN(6328)(spu_context*); void C2_FN(6E40)(spu_context*); void C2_FN(6628)(spu_context*); void C2_FN(6EF8)(spu_context*);
void C2_FN(72E8)(spu_context*); void C2_FN(7300)(spu_context*); void C2_FN(7460)(spu_context*); void C2_FN(7530)(spu_context*);
void C2_FN(7548)(spu_context*); void C2_FN(7A38)(spu_context*); void C2_FN(7E08)(spu_context*); void C2_FN(8780)(spu_context*);
void C2_FN(8788)(spu_context*); void C2_FN(90C0)(spu_context*); void C2_FN(9500)(spu_context*); void C2_FN(9740)(spu_context*);

static __attribute__((noinline, cold)) void c2_odd(spu_context* ctx, void (*fn)(spu_context*), const char* name)
{
    static int said; if (spu_native_mode() == 1 && __atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 20) fprintf(stderr, "[HAND202] %s: a case left to the lifted code\n", name);
    c2_lifted(ctx, fn);
}
/* 39 and 42 may have to ask the runtime for a buffer, which can end or suspend the job: cmds.h then makes the plain call */
static SPU_THREAD_LOCAL int s_c2_left;
#define C2_LEAVE() do { s_c2_left = 1; return; } while (0)
#define C2_ODD(a) do { c2_odd(ctx, C2_FN(a), #a); return; } while (0)
#define C2_ENTER() s_spu_nat_void = 1; uint8_t* const ls = ctx->ls; const uint32_t st = R(3) & SPU_LS_MASK; uint8_t* const S = ls + st; const uint32_t *A = ctx->gpr[4]._u32, *B = ctx->gpr[5]._u32
#define C2_BAD_STATE ((st & 15) || st + 0x500 > SPU_LS_SIZE)
#define H(k) ((k) & 1 ? A[(k) >> 1] & 0xFFFFu : A[(k) >> 1] >> 16)
#define W(o) d4_r32(S + (o))
D4_INL void c2_w(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
D4_INL int c2_in(uint32_t a, uint32_t n) { return a < SPU_LS_SIZE && n <= SPU_LS_SIZE - a; }

/* whole quads; the original reads 128 bytes, then writes them, the odd part first */
D4_INL int c2_copy_ok(uint32_t dst, uint32_t src, uint32_t n) { return !n || (!(n & 15) && c2_in(dst & ~15u, n) && c2_in(src & ~15u, n) && d4_apart(dst & ~15u, n, src & ~15u, n)); }
D4_INL void c2_copy(uint8_t* ls, uint32_t dst, uint32_t src, uint32_t n)
{
    const uint8_t* s = ls + (src & ~15u); uint8_t* d = ls + (dst & ~15u);
    if (n > 512) { memcpy(d, s, n); return; }
    for (; n >= 32; n -= 32, s += 32, d += 32) _mm256_storeu_si256((__m256i*)d, _mm256_loadu_si256((const __m256i*)s));
    if (n) _mm_storeu_si128((__m128i*)d, _mm_loadu_si128((const __m128i*)s));
}

/* ---- blocks of the data moved to working memory, their place noted in the state ---- */
D4_INL int c2_take_ok(uint8_t* S, uint32_t at, uint32_t off, uint32_t n) { n = (n + 15) & ~15u; return c2_copy_ok(at & SPU_LS_MASK, (W(0x90) + off) & SPU_LS_MASK, n) && !(at & 15); }
D4_INL void c2_take(uint8_t* ls, uint8_t* S, uint32_t off, uint32_t n, uint32_t slot)
{
    const uint32_t p = W(0xA0); n = (n + 15) & ~15u;
    c2_w(S + 0xA0, p + n); c2_w(S + slot, p); c2_copy(ls, p & SPU_LS_MASK, (W(0x90) + off) & SPU_LS_MASK, n);
}
#define C2_BLOCK(op, a, n, slot)                                                                    \
static void nat_c2_##op(spu_context* ctx)                                                           \
{                                                                                                   \
    C2_ENTER(); (void)B; if (C2_BAD_STATE || !c2_take_ok(S, W(0xA0), H(1), n)) C2_ODD(a);           \
    c2_take(ls, S, H(1), n, slot);                                                                  \
}
C2_BLOCK(5, 7530, 16, 0x240)
C2_BLOCK(14, 7300, 112, 0x1E0)
C2_BLOCK(15, 72E8, 64, 0x1F0)

static void nat_c2_4(spu_context* ctx)       /* the draw's header; with work left to wait for or to fetch: lifted */
{
    C2_ENTER(); (void)B;
    const uint32_t q = W(0x1D0) & SPU_LS_MASK;
    if (C2_BAD_STATE || (q & 15) || !c2_in(q, 48) || !c2_take_ok(S, W(0xA0), H(1), 144) || d4_r32(ls + q + 0x18) || d4_r32(ls + q + 0x28)
        || !d4_apart(q, 48, W(0xA0) & SPU_LS_MASK, 144) || !d4_apart(q, 48, st, 0x500)) C2_ODD(7548);
    c2_take(ls, S, H(1), 144, 0x1D0); c2_w(S + 0x488, 1);
}
static void nat_c2_6(spu_context* ctx)       /* how many vertices */
{
    C2_ENTER(); (void)B; if (C2_BAD_STATE) C2_ODD(6EF8);
    const uint32_t n = H(1), m = H(3) > n ? H(3) : n;
    c2_w(S + 0x100, n); c2_w(S + 0x104, n - H(2)); c2_w(S + 0x108, ((m + 7) & ~3u) << 4);
}
static void nat_c2_8(spu_context* ctx)       /* the vertex formats (their first u16 is their size) */
{
    C2_ENTER(); (void)B;
    const uint32_t base = W(0x90), a = H(1), b = H(2), sa = (base + a) & SPU_LS_MASK, sb = (base + b) & SPU_LS_MASK;
    if (C2_BAD_STATE || (base & 15) || ((a | b) & 15) || !c2_in(sa, 16) || !c2_in(sb, 16)) C2_ODD(7460);
    const uint32_t p = W(0xA0), na = a ? (d4_r16(ls + sa) + 15) & ~15u : 0, nb = b ? (d4_r16(ls + sb) + 15) & ~15u : 0;
    if (!c2_take_ok(S, p, a, na) || !c2_take_ok(S, p + na, b, nb) || !d4_apart(p & SPU_LS_MASK, na + nb, sb, 16)) C2_ODD(7460);
    if (a) c2_take(ls, S, a, na, 0x2D0);
    if (b) c2_take(ls, S, b, nb, 0x2D4);
}

/* ---- triangles ---- */
static void nat_c2_12(spu_context* ctx)      /* 3 indices each -> 4, the first one twice */
{
    C2_ENTER(); (void)B;
    const uint32_t n = H(2), p = W(0xA0), size = ((n + 7) & ~7u) << 3, s = (W(0x90) + H(1)) & SPU_LS_MASK & ~15u, d = p & SPU_LS_MASK, g = (n + 7) >> 3;
    if (C2_BAD_STATE || (H(0) & 15) || (p & 15) || !c2_in(s, g * 48 + 16) || !c2_in(d, size) || !d4_apart(s, g * 48 + 16, d, size)) C2_ODD(7E08);
    c2_w(S + 0xA0, p + size);
    const __m256i sh = _mm256_broadcastsi128_si256(_mm_setr_epi8(0, 1, 2, 3, 4, 5, 0, 1, 6, 7, 8, 9, 10, 11, 6, 7));
    for (uint32_t i = 0; i < g; i++) {
        const uint8_t* a = ls + s + i * 48;
        for (int k = 0; k < 2; k++, a += 24)
            _mm256_storeu_si256((__m256i*)(ls + d + i * 64 + k * 32), _mm256_shuffle_epi8(_mm256_inserti128_si256(_mm256_castsi128_si256(_mm_loadu_si128((const __m128i*)a)), _mm_loadu_si128((const __m128i*)(a + 12)), 1), sh));
    }
    c2_w(S + 0x110, p); c2_w(S + 0x114, n * 3); c2_w(S + 0x118, H(3) * 3); c2_w(S + 0x11C, 0);
}

/* room in the output buffer; 0 (nothing written) = the lifted code has to change buffers or wait */
D4_INL int c2_room(const uint8_t* S, uint32_t n, uint32_t align)
{
    const uint32_t i = W(0xC0) & ~3u; if (i > 4) return 0;
    const uint32_t b = W(0xC4 + i) & 0x3FFFFu, at = (W(0xD0) + align - 1) & (0u - align);
    return b && ((n + 15) & ~15u) <= b - at + 0x7800u && W(0x430) <= 15 && c2_in(at, (n + 15) & ~15u);
}
D4_INL uint32_t c2_out(uint8_t* ls, uint8_t* S, uint32_t n, uint32_t align, uint32_t slot)
{
    const uint32_t at = (W(0xD0) + align - 1) & (0u - align), k = W(0x430);
    c2_w(S + 0xD0, at + ((n + 15) & ~15u));
    c2_w(S + 0x430, k + 1); c2_w(S + 0x440 + k * 4, slot);
    c2_w(ls + (slot & SPU_LS_MASK), at - W(0xE0));
    return at;
}
/* the same, asking the runtime for a buffer when there is none or it is full (0x4970, called as the lifted code does) */
void C2_FN(4970)(spu_context*);
static __attribute__((noinline)) uint32_t c2_out_new(spu_context* ctx, uint32_t n, uint32_t align, uint32_t slot, uint32_t frame, uint32_t link)
{
    const u128 r0 = ctx->gpr[0], r1 = ctx->gpr[1], r3 = ctx->gpr[3]; const int32_t image = (int32_t)ctx->image_id;
    for (int i = 0; i < 4; i++) ctx->gpr[1]._u32[i] = r1._u32[i] - frame;
    SETV(4, _mm_set1_epi32((int)n)); SETV(5, _mm_set1_epi32((int)align)); SETV(6, _mm_set1_epi32((int)slot)); SETV(7, _mm_setzero_si128());
    ctx->gpr[0] = spu_link(link); ctx->host_depth++; C2_FN(4970)(ctx); spu_drain_call(ctx, link); ctx->host_depth--; spu_img_restore(ctx, image);
    const uint32_t at = R(3); ctx->gpr[0] = r0; ctx->gpr[1] = r1; ctx->gpr[3] = r3;
    return at;
}
D4_INL uint32_t c2_tris(const uint8_t* S) { return ((((W(0x114) - W(0x118)) & 0xFFFFu) * 0xAAABu) >> 17) & 0xFFFFu; }

static void nat_c2_39(spu_context* ctx)      /* the triangles to the output, 3 indices each */
{
    C2_ENTER(); (void)B; (void)A;
    const uint32_t n = c2_tris(S), g = (n + 7) >> 3, s = W(0x110) & SPU_LS_MASK & ~15u;
    if (C2_BAD_STATE || !c2_in(s, g * 64)) C2_LEAVE();
    c2_w(S + 0x410, 1);
    const uint32_t at = c2_room(S, g * 48, 128) ? c2_out(ls, S, g * 48, 128, R(3) + 0x11C) : c2_out_new(ctx, g * 48, 128, R(3) + 0x11C, 64, 0x6ED8);
    const __m128i sh = _mm_setr_epi8(0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, -1, -1, -1, -1);
    for (uint32_t i = 0; i < g; i++) {
        const uint8_t* a = ls + s + i * 64; uint8_t* d = ls + (at & SPU_LS_MASK) + i * 48;
        for (int k = 0; k < 4; k++, a += 16, d += 12) {
            const __m128i q = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)a), sh); const int w = _mm_extract_epi32(q, 2);
            _mm_storel_epi64((__m128i*)d, q); memcpy(d + 8, &w, 4);
        }
    }
}

/* which vertices are kept: unless a cull said so already, all of them */
D4_INL int c2_kept_ok(const uint8_t* S)
{
    const uint32_t n = W(0x104), p = W(0xA0) & SPU_LS_MASK;
    return W(0x340) || (n - 1 < 4080 && !(p & 15) && c2_in(p, n * 2 + 64));
}
D4_INL void c2_kept(uint8_t* ls, uint8_t* S)
{
    if (W(0x340)) return;
    uint32_t a[4]; const uint32_t v = W(0x104);
    for (int i = 0; i < 4; i++) { const uint32_t n = W(0x100 + i * 4); a[i] = W(0xA0 + i * 4); c2_w(S + 0xA0 + i * 4, a[i] + (((n << 1 | n >> 31) + 63) & ~31u)); }
    __m128i q = _mm_setr_epi16(0x08, 0x18, 0x28, 0x38, 0x48, 0x58, 0x68, 0x78); const __m128i sw = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
    uint8_t* d = ls + (a[0] & SPU_LS_MASK);
    for (uint32_t i = 0; i < v; i += 8, d += 16) { _mm_storeu_si128((__m128i*)d, _mm_shuffle_epi8(q, sw)); q = _mm_add_epi16(q, _mm_set1_epi16(0x80)); }
    c2_w(S + 0x340, a[0]); c2_w(S + 0x344, v); c2_w(S + 0x348, 0xFFFFFFFFu); c2_w(S + 0x34C, 0);
}

/* the cull (0xF400) and what it leaves in the state; 38 also makes the list of kept vertices */
D4_INL void c2_cull(spu_context* ctx, const int list)
{
    s_spu_nat_void = 1; uint8_t* const ls = ctx->ls; uint8_t* const S = ls + (R(3) & SPU_LS_MASK);
    const u128 r0 = ctx->gpr[0], r1 = ctx->gpr[1];
    const uint32_t v = W(0x104), n = c2_tris(S), at = (r1._u32[0] - 144 + 32) & SPU_LS_MASK;
    if (list) c2_kept(ls, S);
    const __m128i p = d4_rq(S + 0xA0);
    c2_w(ls + at, n); c2_w(ls + at + 4, v); memset(ls + at + 8, 0, 8);
    for (int i = 0; i < 4; i++) ctx->gpr[1]._u32[i] = r1._u32[i] - 144;
    SETV(3, d4_rq(S + 0x110)); SETV(4, _mm_set1_epi32((int)at)); SETV(5, d4_rq(S + 0x1E0)); SETV(6, d4_rq(S + 0x1F0)); SETV(7, d4_rq(S + 0x240));
    SETV(8, p); SETV(9, list ? d4_rq(S + 0x340) : _mm_setzero_si128()); SETV(10, d4_rq(S + 0x2B0));
    ctx->gpr[0] = spu_link(list ? 0x8628 : 0x8744);
    nat_hand_2e6a_cull(ctx);
    ctx->gpr[0] = r0; ctx->gpr[1] = r1;
    c2_w(S + 0xA0, (uint32_t)_mm_cvtsi128_si32(p));
    c2_w(S + 0x114, d4_r32(ls + at + 8) * 3); c2_w(S + 0x118, 0);
    if (list) { c2_w(S + 0x344, d4_r32(ls + at + 12)); c2_w(S + 0x348, 0); }
}
#define C2_CULL_ODD ((R(3) & 15) || (R(3) & SPU_LS_MASK) + 0x500 > SPU_LS_SIZE || (R(1) & 15) || (R(1) & SPU_LS_MASK) < 0x1000)
static void nat_c2_37(spu_context* ctx) { if (C2_CULL_ODD) C2_ODD(8788); c2_cull(ctx, 0); }
static void nat_c2_38(spu_context* ctx) { if (C2_CULL_ODD || !c2_kept_ok(ctx->ls + (R(3) & SPU_LS_MASK))) C2_ODD(8780); c2_cull(ctx, 1); }

/* ---- skinning ---- */
static void nat_c2_25(spu_context* ctx)      /* the bones: h2 matrices of 4 columns -> 3 rows; or rows as they are */
{
    C2_ENTER(); (void)B;
    const uint32_t n = H(2), p = W(0xA0), s = (W(0x90) + H(1)) & SPU_LS_MASK & ~15u, d = p & SPU_LS_MASK, turn = !(H(0) & 15), g = (n + 1) >> 1;
    uint32_t by[4]; for (int i = 0; i < 4; i++) by[i] = (uint32_t)((int32_t)(int16_t)((A[i] << 16 | A[(i + 1) & 3] >> 16) + 1 & 0xFFFEu) * 48);
    if (C2_BAD_STATE || (p & 15) || n > 1024 || !c2_in(d, g * 96) || !c2_in(s, g * 128) || !d4_apart(d, g * 96, s, g * 128) || !d4_apart(d, g * 96, st, 0x500)) C2_ODD(90C0);
    const __m128i a = d4_rq(S + 0xA0);
    d4_wq(S + 0x160, a); d4_wq(S + 0xA0, _mm_add_epi32(a, _mm_loadu_si128((const __m128i*)by)));
    if (!turn) { c2_copy(ls, d, s, g * 96); return; }
    for (uint32_t i = 0; i < g * 2; i++) {
        const __m128 *q = (const __m128*)(ls + s + i * 64); const __m128 a0 = _mm_loadu_ps((const float*)q), a1 = _mm_loadu_ps((const float*)(q + 1)), a2 = _mm_loadu_ps((const float*)(q + 2)), a3 = _mm_loadu_ps((const float*)(q + 3));
        const __m128 lo = _mm_unpacklo_ps(a0, a1), l2 = _mm_unpacklo_ps(a2, a3), hi = _mm_unpackhi_ps(a0, a1), h2 = _mm_unpackhi_ps(a2, a3);
        float* o = (float*)(ls + d + i * 48);
        _mm_storeu_ps(o, _mm_movelh_ps(lo, l2)); _mm_storeu_ps(o + 4, _mm_movehl_ps(l2, lo)); _mm_storeu_ps(o + 8, _mm_movelh_ps(hi, h2));
    }
}

static void nat_c2_24(spu_context* ctx)      /* the skinning tables; the weights are bytes -> floats */
{
    C2_ENTER();
    uint32_t hs[4], up[4], a0[4], end[4]; const uint32_t base = W(0x90);
    for (int i = 0; i < 4; i++) { up[i] = ((A[i] >> 16) + 15) & 0xFFF0u; hs[i] = ((A[(i + 1) & 3] >> 16) + 16) & ~15u; a0[i] = W(0xA0 + i * 4); }
    for (int i = 0; i < 4; i++) {
        const uint32_t c = B[i] & 0xFFFFu, k = ((A[i] >> 16 & 15) ? c >> 2 : c) + 15 & ~15u;
        end[i] = a0[i] + hs[i] + up[(i + 2) & 3] + up[(i + 3) & 3] + (k << 2);
    }
    const uint32_t p0 = a0[0], p1 = p0 + hs[0], p2 = p1 + up[2], p3 = p2 + up[3], n = ((B[0] & 0xFFFFu) + 15) & ~15u, last = base + H(1) + H(2), w = (base + H(7)) & SPU_LS_MASK;
    const uint32_t d = p0 & SPU_LS_MASK, all = p3 + n * 4 - p0;
    if (C2_BAD_STATE || (H(0) & 15) || B[0] >> 16 || (p0 & 15) || !c2_in(d, all) || !c2_in(w, n + 32) || !d4_apart(d, all, w, n) || !d4_apart(d, all, st, 0x500) || !c2_in(last & SPU_LS_MASK, 16)
        || !c2_copy_ok(d, (base + H(1)) & SPU_LS_MASK, hs[0] - 16) || !c2_copy_ok(p1 & SPU_LS_MASK, (base + H(3)) & SPU_LS_MASK, up[2]) || !c2_copy_ok(p2 & SPU_LS_MASK, (base + H(5)) & SPU_LS_MASK, up[3])
        || !d4_apart(d, all, last & SPU_LS_MASK & ~15u, 16)) C2_ODD(9500);
    for (int i = 0; i < 4; i++) c2_w(S + 0xA0 + i * 4, end[i]);
    c2_w(S + 0x150, p0); c2_w(S + 0x154, p1); c2_w(S + 0x158, p2); c2_w(S + 0x15C, p3);
    c2_copy(ls, d, (base + H(1)) & SPU_LS_MASK, hs[0] - 16);
    { uint8_t* t = ls + (p1 & SPU_LS_MASK) - 16; memcpy(t, ls + (last & SPU_LS_MASK & ~15u), 16); t[last & 15] = 8; }   /* the end code */
    c2_copy(ls, p1 & SPU_LS_MASK, (base + H(3)) & SPU_LS_MASK, up[2]); c2_copy(ls, p2 & SPU_LS_MASK, (base + H(5)) & SPU_LS_MASK, up[3]);
    const __m256 by = _mm256_castsi256_ps(H8_I(0x3B808081)), none = _mm256_setzero_ps();
    for (uint32_t i = 0; i < n; i += 8)
        h8_wq2(ls + (p3 & SPU_LS_MASK) + i * 4, ls + (p3 & SPU_LS_MASK) + i * 4 + 16, _mm256_castps_si256(_mm256_fmadd_ps(_mm256_cvtepi32_ps(_mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i*)(ls + w + i)))), by, none)));
}

static void nat_c2_33(spu_context* ctx)      /* move the vertices (skin.h) and give the tables back */
{
    C2_ENTER(); (void)B;
    const uint32_t kind = H(0) & 7;
    if (C2_BAD_STATE || (kind != 1 && kind != 7) || (R(1) & 15) || (R(1) & SPU_LS_MASK) < 0x1000) C2_ODD(9740);
    const u128 r0 = ctx->gpr[0], r1 = ctx->gpr[1]; const __m128i t = d4_rq(S + 0x150), v = d4_rq(S + 0x2B0);
    for (int i = 0; i < 4; i++) ctx->gpr[1]._u32[i] = r1._u32[i] - 48;
    SETV(3, d4_rq(S + 0x160)); SETV(4, _mm_shuffle_epi32(t, 0x93)); SETV(5, _mm_shuffle_epi32(t, 0x39)); SETV(6, _mm_shuffle_epi32(t, 0x4E)); SETV(7, t);
    SETV(8, v); SETV(9, _mm_shuffle_epi32(v, 0x39)); SETV(10, _mm_shuffle_epi32(v, 0x4E)); ctx->gpr[0] = spu_link(0x97A8);
    if (kind == 1) nat_hand_2e6a_skin1(ctx); else nat_hand_2e6a_skin3(ctx);
    ctx->gpr[0] = r0; ctx->gpr[1] = r1;
    d4_wq(S + 0xA0, _mm_blendv_epi8(d4_rq(S + 0x210), d4_rq(S + 0x150), _mm_cmpeq_epi32(d4_rq(S + 0x230), _mm_setzero_si128())));
}

/* ---- vertex streams ----
 * A format entry: number, kind << 4 | parts, flags << 4 | table index, offset (for input: number, kind << 4 | parts, u16
 * table offset, then the four field widths). The tables hold the scales, then the biases (then what to add first). */
static void nat_c2_10(spu_context* ctx)      /* one packed stream -> floats */
{
    C2_ENTER(); (void)B;
    const uint32_t e = (W(0x2D4) + (H(0) >> 1 & 0x78) + 8) & SPU_LS_MASK, s = W(0x90) + H(1), k = W(0x250), p = W(0xA0), size = (W(0x108) + 15) & ~15u;
    if (C2_BAD_STATE || (e & 7) || !c2_in(e, 16) || k > 15) C2_ODD(7A38);
    const uint32_t id = ls[e], kind = ls[e + 1] >> 4, parts = ls[e + 1] & 15;
    const uint32_t t = ((kind & 4 ? W(0x2D4) : W(0x2D0)) + d4_r16(ls + e + 2)) & SPU_LS_MASK;
    if ((t & 3) || !c2_in(t, parts * 8 + 16) || !d4_apart(e & ~15u, 16, st, 0x500) || !d4_apart(t, parts * 8 + 16, st, 0x500)) C2_ODD(7A38);
    __m128i bits = _mm_cvtepu8_epi32(_mm_cvtsi32_si128((int)(uint32_t)ls[e + 4])); (void)bits;
    const u128 r0 = ctx->gpr[0];
    const __m128i scale = d4_rq(ls + t), bias = d4_rq(ls + t + parts * 4), add = kind & 2 ? d4_rq(ls + t + parts * 8) : _mm_setzero_si128();
    const __m128i all = d4_rq(S + 0xA0);
    c2_w(S + 0x250, k + 1); c2_w(S + 0xA0, p + size);
    if (id - 1 < 5) c2_w(S + 0x2B0 + (id - 1) * 4, p);
    c2_w(S + 0x260 + k * 4, p); S[0x2A0 + k] = (uint8_t)id;
    for (int i = 0; i < 4; i++) { const uint32_t c = W(0x100 + i * 4) + 3 & 0xFFFCu; ctx->gpr[5]._u32[i] = c; }
    if (R(5) == 8) SETV(5, _mm_set1_epi32(12));
    SETV(3, _mm_set1_epi32((int)s)); SETV(4, all);
    for (int i = 0; i < 4; i++) SETV(6 + i, _mm_set1_epi32(ls[e + 4 + i]));
    SETV(10, add); SETV(11, scale); SETV(12, bias); ctx->gpr[0] = spu_link(0x7888);
    nat_hand_2e6a_unpack(ctx);
    ctx->gpr[0] = r0;
}

D4_INL int c2_tame(__m128i v, int used, const int zero_ok)      /* the used lanes: exponents far from both ends */
{
    const __m128i e = _mm_and_si128(_mm_srli_epi32(v, 23), _mm_set1_epi32(255));
    __m128i bad = _mm_or_si128(_mm_cmpgt_epi32(_mm_set1_epi32(28), e), _mm_cmpgt_epi32(e, _mm_set1_epi32(226)));
    if (zero_ok) bad = _mm_andnot_si128(_mm_cmpeq_epi32(_mm_slli_epi32(v, 1), _mm_setzero_si128()), bad);
    return !(_mm_movemask_ps(_mm_castsi128_ps(bad)) & ((1 << used) - 1));
}
static void nat_c2_42(spu_context* ctx)      /* the vertices to the output in the draw's format */
{
    C2_ENTER(); (void)B;
    const uint32_t k = H(0) >> 4 & 7, base = W(0x2D0) & SPU_LS_MASK, alt = W(0x2D4) & SPU_LS_MASK;
    if (C2_BAD_STATE || (base & 15) || !c2_in(base, 0x10010) || W(0x320 + k * 4) || !c2_kept_ok(S) || (R(1) & 15) || (R(1) & SPU_LS_MASK) < 0x1000) C2_LEAVE();
    const uint32_t f = base + d4_r16(ls + base + 2 * k + 2); if ((f & 3) || !c2_in(f, 0x400)) C2_LEAVE();
    const uint32_t parts_n = d4_r16(ls + f), stride = d4_r16(ls + f + 2), had = W(0x340), n = ((had ? W(0x344) : W(0x104)) + 3) & ~3u;
    if (n > 8192 || parts_n > 16 || (uint64_t)n * stride > 0x7800) C2_LEAVE();
    if (!s_h8_ready) h8_init();
    c2_kept(ls, S);
    const uint32_t slot = R(3) + 0x300 + k * 4, out = c2_room(S, n * stride, 16) ? c2_out(ls, S, n * stride, 16, slot) : c2_out_new(ctx, n * stride, 16, slot, 1040, 0x6774);
    const uint8_t *tab = ls + f + 4 + parts_n * 4; const u128 r0 = ctx->gpr[0], r1 = ctx->gpr[1], r3 = ctx->gpr[3]; const __m128i kept = d4_rq(S + 0x340);
    for (uint32_t i = 0; i < parts_n; i++) {
        const uint8_t* e = ls + f + 4 + i * 4;
        const uint32_t kind = e[1] >> 4, parts = e[1] & 15, flags = e[2] >> 4, idx = e[2] & 15;
        int w = _mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128((const __m128i*)(S + 0x2A0)), _mm_set1_epi8((char)e[0])));
        if (!w) continue;
        w = __builtin_ctz((unsigned)w);
        __m128 scale = _mm_set1_ps(1.0f), bias = _mm_setzero_ps(); int odd = kind != 0 && kind != 1 && kind != 4;
        if (!odd && kind) {
            const int used = kind == 4 ? 3 : (int)parts;
            if (flags & 8) {
                const uint32_t t = (flags & 4 ? alt : base) + d4_r16(tab + 2 * idx);
                if ((t & 3) || used > 4 || !c2_in(t, 48)) odd = 1;
                else {
                    const __m128i s = d4_rq(ls + t), b = d4_rq(ls + t + parts * 4);
                    if (!c2_tame(s, used, 0) || !c2_tame(b, used, 1)) odd = 1;
                    else {
                        const __m128 on = _mm_castsi128_ps(_mm_cmpgt_epi32(_mm_set1_epi32(used), _mm_setr_epi32(0, 1, 2, 3))), x = _mm_blendv_ps(_mm_set1_ps(1.0f), _mm_castsi128_ps(s), on);
                        const __m128 r = _mm256_castps256_ps128(h8_rcp_est(_mm256_set_m128(x, x))), inv = _mm_fmadd_ps(_mm_fnmadd_ps(r, x, _mm_set1_ps(1.0f)), r, r);
                        scale = inv; bias = _mm_mul_ps(_mm_xor_ps(_mm_and_ps(_mm_castsi128_ps(b), on), _mm_set1_ps(-0.0f)), inv);
                    }
                }
            }
            const __m128 k1 = _mm_set1_ps(d4_rf(ls + 0x10480 + kind * 4)), k2 = _mm_set1_ps(d4_rf(ls + 0x10460 + kind * 4));
            scale = _mm_mul_ps(k1, scale); bias = _mm_fmadd_ps(k1, bias, k2);
        }
        const uint32_t to = out + e[3];
        if (odd) {       /* shorts, bytes, strange scales: the lifted 0x6328 */
            for (int j = 0; j < 4; j++) ctx->gpr[1]._u32[j] = r1._u32[j] - 1040;
            const uint32_t a[10] = { f + 4 + i * 4, st + 0x2A0, base, alt, f + 4 + parts_n * 4, st + 0x260, out, stride, 0, n };
            for (int j = 0; j < 10; j++) SETV(3 + j, _mm_set1_epi32((int)a[j]));
            SETV(11, kept); SETV(13, _mm_setzero_si128()); ctx->gpr[0] = spu_link(0x67E0);
            c2_odd(ctx, C2_FN(6328), "6328");
            ctx->gpr[1] = r1; continue;
        }
        SETV(3, _mm_set1_epi32((int)W(0x260 + w * 4))); SETV(4, _mm_set1_epi32((int)to)); SETV(5, _mm_set1_epi32((int)stride)); SETV(6, _mm_set1_epi32((int)parts));
        SETV(7, kept); SETV(8, _mm_set1_epi32((int)n)); SETV(9, _mm_castps_si128(scale)); SETV(10, _mm_castps_si128(bias)); ctx->gpr[0] = spu_link(0x67E0);
        if (kind == 0) nat_hand_2e6a_floats(ctx); else if (kind == 1) nat_hand_2e6a_halves(ctx); else nat_hand_2e6a_packed(ctx);
    }
    ctx->gpr[0] = r0; ctx->gpr[1] = r1; ctx->gpr[3] = r3;
}

/* the commands by number; the others run lifted */
static void (*const s_c2_ops[48])(spu_context*) = {
    [4] = nat_c2_4, [5] = nat_c2_5, [6] = nat_c2_6, [8] = nat_c2_8, [10] = nat_c2_10, [12] = nat_c2_12, [14] = nat_c2_14, [15] = nat_c2_15,
    [24] = nat_c2_24, [25] = nat_c2_25, [33] = nat_c2_33, [37] = nat_c2_37, [38] = nat_c2_38, [39] = nat_c2_39, [42] = nat_c2_42 };
#undef R
#undef RV
#undef SETV
#undef H
#undef W
