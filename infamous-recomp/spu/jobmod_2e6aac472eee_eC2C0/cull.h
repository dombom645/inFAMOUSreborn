/* local: the triangle culling of the character job (jobmod_2e6aac472eee, image 202: LS 0xF400..0x1028C), by hand.
 *
 * Every vertex is taken to the screen, every triangle that cannot show is dropped (outside the screen, facing away, no
 * area, touching no pixel centre), the index list is packed in place, and (with a `used` list) so are the vertices:
 * the list of those still used is written and the indices are renumbered to match.
 *
 *   r3 triangles, 4 x u16 (a, b, c, unused), in place       r4 counts u32: 0 triangles, 1 vertices, 2 kept, 3 used (out)
 *   r5 view: +0 u8 sample layout, +1 s8 mirrored, +8 u16 x0 x1 y0 y1, +16 4x4 matrix (columns), +80 pixel offset
 *   r6 4x4 model matrix or 0    r7 s8 > 0: both faces show    r8 scratch, 16 bytes a vertex    r9 used list (u16) or 0
 *   r10 positions, 16 bytes each (xyz)
 *
 * Layouts 4 and 5 (several samples a pixel: the loop at 0xFB10) stay with the lifted code.
 * What lies behind the last entry of a list ends up exactly as the lifted code leaves it. */
#pragma once
#include <stdlib.h>
#include "../hand8.h"

void jobmod_2e6aac472eee_eC2C0_rc_spu_func_0000F400(spu_context* ctx);

/* a native hands this call back to the lifted function */
static __attribute__((noinline, cold)) void c2_lifted(spu_context* ctx, void (*fn)(spu_context*))
{
    const uint32_t ret = ctx->gpr[0]._u32[0]; const int was = s_spu_nat_busy;
    s_spu_nat_busy = 1; ctx->host_depth++; fn(ctx); spu_drain_call(ctx, ret); ctx->host_depth--; s_spu_nat_busy = was;
}

enum { CULL_VERTS = 4096 };
typedef struct __attribute__((aligned(32))) {
    float v[CULL_VERTS][4];          /* screen x, y; mask: in front of the near plane; mask: behind the far plane */
    uint32_t k[CULL_VERTS];          /* the new index of a vertex that is used */
    uint8_t used[CULL_VERTS] __attribute__((aligned(32)));
} cull_work;
static SPU_THREAD_LOCAL cull_work* s_cull;

typedef struct { __m128 c0, c1, c2, c3; } cull_mat;   /* columns */
D4_INL __m128 cull_col(const cull_mat* m, __m128 c)   /* m * c */
{
    return _mm_fmadd_ps(_mm_shuffle_ps(c, c, 0xFF), m->c3, _mm_fmadd_ps(_mm_shuffle_ps(c, c, 0xAA), m->c2,
           _mm_fmadd_ps(_mm_shuffle_ps(c, c, 0x55), m->c1, _mm_mul_ps(_mm_shuffle_ps(c, c, 0x00), m->c0))));
}
D4_INL __m128 cull_comb(__m128 w, float a, __m128 p, float b) { return _mm_fmadd_ps(d4_sp(a), w, _mm_mul_ps(p, d4_sp(b))); }
typedef struct { __m256 x, y, z, w; } cull_row;
D4_INL cull_row cull_row_of(__m128 r) { cull_row o = { H8_S(d4_lane(r, 0)), H8_S(d4_lane(r, 1)), H8_S(d4_lane(r, 2)), _mm256_set1_ps(_mm_cvtss_f32(_mm_shuffle_ps(r, r, 0xFF))) }; return o; }
D4_INL __m256 cull_dot(const cull_row* r, __m256 x, __m256 y, __m256 z)
{
    return _mm256_fmadd_ps(z, r->z, _mm256_fmadd_ps(r->y, y, _mm256_fmadd_ps(r->x, x, r->w)));
}

/* model space -> screen, 8 at a time (n is a multiple of 4; the table has room for the last half) */
static void cull_screen(const uint8_t* ls, uint32_t view, uint32_t model, const uint8_t* pos, uint32_t n, float (*out)[4])
{
    cull_mat m;
    if ((int32_t)model > 0) {
        const uint8_t* p = ls + (model & SPU_LS_MASK & ~15u);
        m.c0 = d4_finq(d4_rq(p)); m.c1 = d4_finq(d4_rq(p + 16)); m.c2 = d4_finq(d4_rq(p + 32)); m.c3 = d4_finq(d4_rq(p + 48));
    } else {
        m.c0 = _mm_setr_ps(1, 0, 0, 0); m.c1 = _mm_setr_ps(0, 1, 0, 0); m.c2 = _mm_setr_ps(0, 0, 1, 0); m.c3 = _mm_setr_ps(0, 0, 0, 1);
    }
    const uint8_t* vw = ls + view;
    const __m128 px = cull_col(&m, d4_finq(d4_rq(vw + 16))), py = cull_col(&m, d4_finq(d4_rq(vw + 32)));
    const __m128 pz = cull_col(&m, d4_finq(d4_rq(vw + 48))), pw = cull_col(&m, d4_finq(d4_rq(vw + 64)));
    /* the pixel scale and offset; half a pixel goes on top (less for a multisampled layout) */
    const float half = vw[0] ? d4_add(d4_opaque(0.5f), d4_f(0xBE80BE80u)) : 0.5f;
    const float sx = d4_add(0.0f, d4_rf(vw + 80)), ox = d4_add(half, d4_rf(vw + 84));
    const float sy = d4_add(0.0f, d4_rf(vw + 88)), oy = d4_add(half, d4_rf(vw + 92));
    const cull_row X = cull_row_of(cull_comb(pw, ox, px, sx)), Y = cull_row_of(cull_comb(pw, oy, py, sy)), Z = cull_row_of(pz), W = cull_row_of(pw);
    const __m256 sign = _mm256_castsi256_ps(H8_I(0x80000000u)), grid = H8_S(0.015625f);
    for (uint32_t i = 0; i < n; i += 8) {
        const uint8_t* p = pos + i * 16;
        const __m256i a = h8_rq2(p, p + 64), b = h8_rq2(p + 16, p + 80), c = h8_rq2(p + 32, p + 96), d = h8_rq2(p + 48, p + 112);
        const __m256i ab = _mm256_unpacklo_epi32(a, b), cd = _mm256_unpacklo_epi32(c, d);
        const __m256 x = h8_finq(_mm256_unpacklo_epi64(ab, cd)), y = h8_finq(_mm256_unpackhi_epi64(ab, cd));
        const __m256 z = h8_finq(_mm256_unpacklo_epi64(_mm256_unpackhi_epi32(a, b), _mm256_unpackhi_epi32(c, d)));
        const __m256 w = cull_dot(&W, x, y, z), aw = _mm256_andnot_ps(sign, w), e = h8_rcp_est(aw);
        const __m256 iw = _mm256_fmadd_ps(e, _mm256_fnmadd_ps(e, w, H8_S(1.0f)), e);
        const __m256 cz = cull_dot(&Z, x, y, z);
        __m256 o0 = _mm256_fmsub_ps(iw, cull_dot(&X, x, y, z), grid), o1 = _mm256_fmsub_ps(cull_dot(&Y, x, y, z), iw, grid);
        __m256 o2 = _mm256_cmp_ps(_mm256_or_ps(w, sign), cz, _CMP_GT_OQ), o3 = _mm256_cmp_ps(cz, aw, _CMP_GT_OQ);
        h8_transpose(&o0, &o1, &o2, &o3);
        _mm_store_ps(out[i], _mm256_castps256_ps128(o0));     _mm_store_ps(out[i + 4], _mm256_extractf128_ps(o0, 1));
        _mm_store_ps(out[i + 1], _mm256_castps256_ps128(o1)); _mm_store_ps(out[i + 5], _mm256_extractf128_ps(o1, 1));
        _mm_store_ps(out[i + 2], _mm256_castps256_ps128(o2)); _mm_store_ps(out[i + 6], _mm256_extractf128_ps(o2, 1));
        _mm_store_ps(out[i + 3], _mm256_castps256_ps128(o3)); _mm_store_ps(out[i + 7], _mm256_extractf128_ps(o3, 1));
    }
}

/* corner c of 8 triangles as columns x, y, near mask, far mask */
D4_INL void cull_corner(float (*v)[4], const uint16_t* t, __m256* x, __m256* y, __m256* nr, __m256* fr)
{
#define CULL_2(i) _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_load_ps(v[t[(i) * 4]])), _mm_load_ps(v[t[(i) * 4 + 16]]), 1)
    *x = CULL_2(0); *y = CULL_2(1); *nr = CULL_2(2); *fr = CULL_2(3);
#undef CULL_2
    h8_transpose(x, y, nr, fr);
}
#define CULL_MIN(a, b) _mm256_min_ps(a, b)
#define CULL_MAX(a, b) _mm256_max_ps(a, b)

/* packs the visible triangles to the front; returns how many */
static uint32_t cull_triangles(uint8_t* tri, uint32_t n, const uint8_t* view, int both, float (*v)[4])
{
    const __m256 W = H8_S(d4_sub(d4_flt((int)d4_r16(view + 10)), d4_flt((int)d4_r16(view + 8))));
    const __m256 H = H8_S(d4_sub(d4_flt((int)d4_r16(view + 14)), d4_flt((int)d4_r16(view + 12))));
    const __m256 flip = _mm256_castsi256_ps(H8_I((int8_t)view[1] > 0 ? 0x80000000u : 0)), facing = _mm256_castsi256_ps(H8_I(both ? 0 : -1));
    const __m256i centre = H8_I(view[0] ? -1 : -2);
    const __m256 sign = _mm256_castsi256_ps(H8_I(0x80000000u)), tiny = _mm256_castsi256_ps(H8_I(0x28800000)), eps = H8_S(d4_f(0x34000000u)), pad = H8_S(0.03125f);
    const uint32_t end = (n + 3) & ~3u;
    uint32_t at = 0; uint64_t lo = 0;
    for (uint32_t i = 0; i < end; i += 8) {
        const __m256i q0 = _mm256_loadu_si256((const __m256i*)(tri + i * 8)), q1 = _mm256_loadu_si256((const __m256i*)(tri + i * 8 + 32));
        const __m256i sw = _mm256_set1_epi16(0x0FFF);
        uint16_t t[32] __attribute__((aligned(32))); uint64_t raw[8] __attribute__((aligned(32)));
        _mm256_store_si256((__m256i*)raw, q0); _mm256_store_si256((__m256i*)(raw + 4), q1);
        _mm256_store_si256((__m256i*)t, _mm256_and_si256(_mm256_or_si256(_mm256_slli_epi16(q0, 8), _mm256_srli_epi16(q0, 8)), sw));
        _mm256_store_si256((__m256i*)(t + 16), _mm256_and_si256(_mm256_or_si256(_mm256_slli_epi16(q1, 8), _mm256_srli_epi16(q1, 8)), sw));
        __m256 x0, y0, n0, f0, x1, y1, n1, f1, x2, y2, n2, f2;
        cull_corner(v, t, &x0, &y0, &n0, &f0); cull_corner(v, t + 1, &x1, &y1, &n1, &f1); cull_corner(v, t + 2, &x2, &y2, &n2, &f2);
        /* twice the area, pushed up by the rounding error it may carry: exactly that error = no area */
        const __m256 ay = _mm256_sub_ps(y2, y0), by = _mm256_sub_ps(y1, y0), ax = _mm256_sub_ps(x2, x0), bx = _mm256_sub_ps(x1, x0);
        const __m256 size = _mm256_add_ps(_mm256_add_ps(_mm256_andnot_ps(sign, ay), _mm256_andnot_ps(sign, by)), _mm256_add_ps(_mm256_andnot_ps(sign, ax), _mm256_andnot_ps(sign, bx)));
        const __m256 err = _mm256_fmadd_ps(size, eps, tiny);
        const __m256 area = _mm256_fmadd_ps(ax, by, _mm256_fnmadd_ps(bx, ay, err));
        const __m256 flat = _mm256_castsi256_ps(_mm256_cmpeq_epi32(_mm256_castps_si256(err), _mm256_castps_si256(area)));
        const __m256 nx = CULL_MIN(CULL_MIN(x1, x0), x2), ny = CULL_MIN(CULL_MIN(y1, y0), y2);
        const __m256 mx = _mm256_add_ps(CULL_MAX(x2, CULL_MAX(x0, x1)), pad), my = _mm256_add_ps(CULL_MAX(y2, CULL_MAX(y0, y1)), pad);
        /* no pixel centre between min and max on an axis */
        const __m256i hx = _mm256_sub_epi32(h8_int(_mm256_add_ps(nx, nx)), _mm256_and_si256(h8_int(_mm256_add_ps(mx, mx)), centre));
        const __m256i hy = _mm256_sub_epi32(h8_int(_mm256_add_ps(ny, ny)), _mm256_and_si256(h8_int(_mm256_add_ps(my, my)), centre));
        const __m256 hit = _mm256_castsi256_ps(_mm256_and_si256(hx, hy));
        /* a triangle through the near plane has no usable facing */
        const __m256 allnear = _mm256_and_ps(_mm256_and_ps(n0, n1), n2), anynear = _mm256_or_ps(_mm256_or_ps(n0, n1), n2);
        const __m256 back = _mm256_and_ps(_mm256_andnot_ps(_mm256_andnot_ps(allnear, anynear), _mm256_xor_ps(area, flip)), facing);
        __m256 out = _mm256_or_ps(_mm256_or_ps(flat, _mm256_xor_ps(hit, sign)), _mm256_or_ps(back, allnear));
        out = _mm256_or_ps(out, _mm256_or_ps(_mm256_and_ps(_mm256_and_ps(f0, f1), f2), _mm256_or_ps(mx, my)));
        out = _mm256_or_ps(out, _mm256_or_ps(_mm256_cmp_ps(nx, W, _CMP_GT_OQ), _mm256_cmp_ps(ny, H, _CMP_GT_OQ)));
        uint32_t vis = ~(uint32_t)_mm256_movemask_ps(out) & 0xFF;
        if (n - i < 8) vis &= (1u << (n - i)) - 1;
        if (i + 8 < end) {
            const uint32_t all = vis;
            for (; vis; vis &= vis - 1) { memcpy(tri + at * 8, raw + __builtin_ctz(vis), 8); at++; }
            /* `lo` as the loop below would leave it */
            if (at & 1) memcpy(&lo, tri + at * 8 - 8, 8);
            else if (!(all >> 7)) lo = raw[7];
            else memcpy(&lo, tri + at * 8 - 16, 8);
            continue;
        }
        const uint32_t m = end - i < 8 ? end - i : 8;
        for (uint32_t j = 0; j < m; j++) {   /* 16-byte stores: the other half repeats the triangle stored before */
            uint8_t* q = tri + (at >> 1) * 16; const uint64_t T = raw[j];
            const int odd = at & 1;
            const uint64_t a = odd ? lo : T, b = odd ? T : lo;
            memcpy(q, &a, 8); memcpy(q + 8, &b, 8);
            lo = a; at += vis >> j & 1;
        }
    }
    return at;
}

/* k[v ^ 3] = vertex v is used: read from the top, that is the order of the list (groups of four from the last to the first) */
D4_INL void cull_mark(uint8_t* ls, uint8_t* k, const uint8_t* t, uint32_t rn, uint32_t slots)
{
    uint64_t q; memcpy(&q, t, 8); q = __builtin_bswap64(q);
    for (int s = 48; s >= 16; s -= 16) {
        const uint32_t v = (uint32_t)(q >> s) & 0xFFF;
        if (__builtin_expect(v < rn, 1)) k[v ^ 3] = 0xFF;
        else memset(ls + ((slots + v * 16) & SPU_LS_MASK & ~15u), 0xFF, 16);
    }
}
/* renumbers the kept triangles and lists the vertices they use; returns how many */
static uint32_t cull_vertices(spu_context* ctx, uint8_t* tri, uint32_t kept, uint32_t verts, uint32_t slots, uint32_t list, const int keep)
{
    uint8_t* ls = ctx->ls; uint32_t* k = s_cull->k; uint8_t* used = s_cull->used;
    const uint32_t rn = (verts + 3) & ~3u, pad = -kept & 3, groups = (kept + 3) >> 2;
    memset(used, 0, (rn + 31) & ~31u);
    const uint32_t outright = kept & ~3u;
    for (uint32_t i = 0; i < outright; i++) cull_mark(ls, used, tri + i * 8, rn, slots);
    if (pad) {   /* the last group: spare places mark its first triangles again (one kept: the stale second one too) */
        const uint8_t* last = tri + outright * 8;
        for (uint32_t i = 0; i < (kept & 3); i++) cull_mark(ls, used, last + i * 8, rn, slots);
        if (pad == 3) cull_mark(ls, used, last + 8, rn, slots);
    }
    uint8_t* out = ls + list; uint32_t n = 0, bits[CULL_VERTS / 32]; const uint32_t tail = !used[0];
    for (uint32_t w = (rn + 31) >> 5; w--; ) {
        uint32_t m = (uint32_t)_mm256_movemask_epi8(_mm256_load_si256((const __m256i*)(used + w * 32))); bits[w] = m;
        while (m) {
            const uint32_t b = 31 - (uint32_t)__builtin_clz(m), v = (w * 32 + b) ^ 3;
            k[v] = n; d4_w16(out + n * 2, v * 16); n++; m ^= 1u << b;
        }
    }
    if (keep) {   /* the scratch as the original leaves it: a vertex's place holds how many came before it */
        uint32_t c = 0;
        for (uint32_t g = rn; g; ) { g -= 4; for (uint32_t i = g; i < g + 4; i++) { _mm_storeu_si128((__m128i*)(ls + slots + i * 16), _mm_set1_epi32((int)__builtin_bswap32(c))); c += used[i ^ 3] & 1; } }
    }
    /* the last quad of the list is stored whole: behind its entries come the ones before them */
    const uint32_t m = n & 7;
    if (m || tail) {
        const uint32_t h = rn * 16 - 16;
        uint8_t was[16]; uint8_t* q = out + (n - m) * 2;
        for (uint32_t i = 0; i < 8 - m; i++) {
            const int32_t e = (int32_t)(n - 8 + i);
            if (e >= 0) memcpy(was + i * 2, out + e * 2, 2);
            else d4_w16(was + i * 2, (e & 1) ? h >> 8 & 0xFF : h & 0xFFFF);
        }
        memcpy(q + m * 2, was, (8 - m) * 2);
    }
    for (uint32_t i = kept; i < groups * 4; i++)   /* spare places may name vertices nobody uses: they get the count so far */
        for (int c = 0; c < 3; c++) {
            const uint32_t v = d4_r16(tri + i * 8 + c * 2) & 0xFFF, b = v ^ 3; uint32_t w = b >> 5, m = 0;
            if (v >= rn || used[b]) continue;
            m = (uint32_t)__builtin_popcount(bits[w] >> (b & 31));
            while (++w < (rn + 31) >> 5) m += (uint32_t)__builtin_popcount(bits[w]);
            k[v] = m;
        }
    for (uint32_t i = 0; i < groups * 4; i++) {   /* the spare places too */
        uint8_t* t = tri + i * 8; uint32_t r[3];
        for (int c = 0; c < 3; c++) {
            const uint32_t v = d4_r16(t + c * 2) & 0xFFF;
            r[c] = __builtin_expect(v < rn, 1) ? k[v] : d4_r16(ls + ((slots + v * 16) & SPU_LS_MASK & ~15u) + 2);
        }
        const uint64_t q = __builtin_bswap64((uint64_t)(r[0] & 0xFFFF) << 48 | (uint64_t)(r[1] & 0xFFFF) << 32 | (r[2] & 0xFFFF) << 16);
        memcpy(t, &q, 8);
    }
    return n;
}

/* the scratch area is dead once the command ends: it is only filled in for the replay's whole-store comparison */
static __attribute__((noinline, cold)) int cull_keep_ask(void) { const char* e = getenv("SPU_JOBREPLAY_LS"); return e && atoi(e) == 2; }
static void nat_hand_2e6a_cull(spu_context* ctx)
{
    uint8_t* ls = ctx->ls;
#define R(i) (ctx->gpr[i]._u32[0])
    const uint32_t tri = R(3) & SPU_LS_MASK, cnt = R(4) & SPU_LS_MASK, view = R(5) & SPU_LS_MASK, both = R(7) & SPU_LS_MASK, slots = R(8) & SPU_LS_MASK, list = R(9) & SPU_LS_MASK, pos = R(10) & SPU_LS_MASK;
    const uint32_t n = d4_r32(ls + (cnt & ~15u)), verts = d4_r32(ls + (cnt & ~15u) + 4);
    if (n == 0) return;
    if (__builtin_expect(((tri | cnt | view | both | slots | list | pos) & 15) || ls[view] == 4 || ls[view] == 5 || verts - 1 >= CULL_VERTS || n > 16384
        || tri + n * 8 + 64 > SPU_LS_SIZE || slots + verts * 16 + 64 > SPU_LS_SIZE || pos + verts * 16 + 128 > SPU_LS_SIZE || list + verts * 2 + 32 > SPU_LS_SIZE, 0)) {
        c2_lifted(ctx, jobmod_2e6aac472eee_eC2C0_rc_spu_func_0000F400); return;
    }
    if (__builtin_expect(!s_cull, 0)) { s_cull = (cull_work*)_mm_malloc(sizeof *s_cull, 64); memset(s_cull, 0, sizeof *s_cull); }
    if (__builtin_expect(!s_h8_ready, 0)) h8_init();
    const uint32_t rn = (verts + 3) & ~3u;
    static int s_keep = -1; if (__builtin_expect(s_keep < 0, 0)) s_keep = cull_keep_ask();
    if (!s_keep) { s_spu_nat_skip = slots; s_spu_nat_skipn = rn * 16; }
    cull_screen(ls, view, R(6), ls + pos, rn, s_cull->v);
    { const u128 link = ctx->gpr[0]; for (int i = 0; i < 4; i++) { const uint32_t b = __builtin_bswap32(link._u32[i]); memcpy(ls + ((R(1) + 16) & SPU_LS_MASK & ~15u) + i * 4, &b, 4); } }
    const uint32_t kept = cull_triangles(ls + tri, n, ls + view, (int32_t)R(7) > 0 && (int8_t)ls[both] > 0, s_cull->v);
    const uint32_t k = __builtin_bswap32(kept); memcpy(ls + cnt + 8, &k, 4);
    if (!kept || (int32_t)R(9) <= 0) {
        if (s_keep) for (uint32_t i = 0; i < rn; i++) d4_wq(ls + slots + i * 16, _mm_load_si128((const __m128i*)s_cull->v[i]));
        return;
    }
    const uint32_t used = __builtin_bswap32(cull_vertices(ctx, ls + tri, kept, verts, slots, list, s_keep));
    memcpy(ls + cnt + 12, &used, 4);
    const uint32_t step = (kept * 8 + 31) & ~31u;
    for (int i = 0; i < 4; i++) ctx->gpr[3]._u32[i] += step;
#undef R
}
