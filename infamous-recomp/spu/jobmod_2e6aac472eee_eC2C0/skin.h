/* local: the skinning of the character job (jobmod_2e6aac472eee, image 202: LS 0xDC40 and 0xDC78..0xF3FC), by hand.
 *
 * Vertices come in groups of four, in place. A code byte a group says where its matrices (3 rows of 4 floats, 48 bytes) come from:
 *
 *   0  the same as the group before          2  one bone a vertex            4  one bone for all four
 *   6  several bones, the same for all four  10 several bones a vertex       8, 12, 14  the end
 *
 * With several bones every bone has a quad of weights (one a vertex); there are at least two, and bit 2 of the bone
 * offset says that another follows. Bones a vertex come as four offsets in the order 1, 0, 3, 2.
 *
 *   r3 bones   r4 weights (f32x4)   r5 offsets for codes 4, 6 (u16)   r6 offsets for codes 2, 10 (4 x u16)   r7 codes
 *   r8 positions   r9 normals (turned by the cofactors)   r10 tangents (turned by the matrix)
 *
 * 0xDC40 moves positions only (w = z, but in the last group), 0xDC78 all three; 0xDC60 (two) was never seen and stays with the lifted code. */
#pragma once
#include "../hand8.h"

/* the matrices of a group, by column: r[row][column] holds one value a vertex; k the cofactors, in input order */
typedef struct { __m128 r[3][4], k[3][3]; } skin_mats;

D4_INL __m256 skin_fin8(__m256i v, const int clamp) { return clamp ? h8_finq(v) : _mm256_castsi256_ps(v); }
D4_INL __m128 skin_fin4(__m128i v, const int clamp) { return clamp ? d4_finq(v) : _mm_castsi128_ps(v); }
typedef struct { __m256 e[3], o[3]; } skin_rows;   /* rows of the vertices 0|2 and 1|3 */
D4_INL void skin_load(skin_rows* R, const uint8_t* b0, const uint8_t* b1, const uint8_t* b2, const uint8_t* b3, const int clamp)
{
    for (int i = 0; i < 3; i++) { R->e[i] = skin_fin8(h8_rq2(b0 + i * 16, b2 + i * 16), clamp); R->o[i] = skin_fin8(h8_rq2(b1 + i * 16, b3 + i * 16), clamp); }
}
D4_INL void skin_columns(skin_mats* M, const skin_rows* R)
{
    for (int i = 0; i < 3; i++) {
        const __m256 lo = _mm256_unpacklo_ps(R->e[i], R->o[i]), hi = _mm256_unpackhi_ps(R->e[i], R->o[i]);
        const __m128 a = _mm256_castps256_ps128(lo), b = _mm256_extractf128_ps(lo, 1), c = _mm256_castps256_ps128(hi), d = _mm256_extractf128_ps(hi, 1);
        M->r[i][0] = _mm_movelh_ps(a, b); M->r[i][1] = _mm_movehl_ps(b, a); M->r[i][2] = _mm_movelh_ps(c, d); M->r[i][3] = _mm_movehl_ps(d, c);
    }
}
typedef struct { const uint8_t *bones, *w, *one, *four; } skin_in;
#define SKIN_OFS(p) (d4_r16(p) & 0xFFF0u)

/* the matrices for code 2, 4, 6 or 10, and (normals) their cofactors; the two kinds round differently */
D4_INL void skin_matrices(skin_mats* M, skin_in* S, uint32_t code, const int normals, const int clamp)
{
    const uint8_t* B = S->bones;
#define A(i) M->r[0][i]
#define Bb(i) M->r[1][i]
#define C(i) M->r[2][i]
    if (code == 4) {
        const uint8_t* b = B + SKIN_OFS(S->one); S->one += 2;
        for (int i = 0; i < 3; i++) {
            const __m128 q = skin_fin4(d4_rq(b + i * 16), clamp);
            M->r[i][0] = _mm_shuffle_ps(q, q, 0x00); M->r[i][1] = _mm_shuffle_ps(q, q, 0x55); M->r[i][2] = _mm_shuffle_ps(q, q, 0xAA); M->r[i][3] = _mm_shuffle_ps(q, q, 0xFF);
        }
        if (normals) {
#define X(p, q, i, j) _mm_fnmadd_ps(q(i), p(j), _mm_mul_ps(p(i), q(j)))   /* p[i] q[j] - q[i] p[j] */
            M->k[0][2] = X(Bb, C, 0, 1); M->k[0][0] = X(Bb, C, 1, 2); M->k[0][1] = X(Bb, C, 2, 0);
            M->k[1][2] = X(C, A, 0, 1);  M->k[1][0] = X(C, A, 1, 2);  M->k[1][1] = X(C, A, 2, 0);
            M->k[2][2] = X(A, Bb, 0, 1); M->k[2][0] = X(A, Bb, 1, 2); M->k[2][1] = X(A, Bb, 2, 0);
#undef X
        }
        return;
    }
    skin_rows R;
    if (code == 2) {
        const uint8_t* o = S->four; S->four += 8;
        skin_load(&R, B + SKIN_OFS(o + 2), B + SKIN_OFS(o), B + SKIN_OFS(o + 6), B + SKIN_OFS(o + 4), clamp);
    } else {
        for (int n = 0; ; n++) {
            const __m128 w = skin_fin4(d4_rq(S->w), clamp); S->w += 16;
            const __m256 ww = _mm256_set_m128(_mm_unpackhi_ps(w, w), _mm_unpacklo_ps(w, w));   /* 0 0 1 1 | 2 2 3 3 */
            const __m256 we = _mm256_shuffle_ps(ww, ww, 0x00), wo = _mm256_shuffle_ps(ww, ww, 0xFF);
            skin_rows Q; uint32_t flag;
            if (code == 6) { const uint32_t o = d4_r16(S->one); const uint8_t* b = B + (o & 0xFFF0u); S->one += 2; flag = o; skin_load(&Q, b, b, b, b, clamp); }
            else {
                const uint8_t* o = S->four; S->four += 8; flag = d4_r16(o + 6);
                skin_load(&Q, B + SKIN_OFS(o + 2), B + SKIN_OFS(o), B + SKIN_OFS(o + 6), B + SKIN_OFS(o + 4), clamp);
            }
            for (int i = 0; i < 3; i++) {
                R.e[i] = n ? _mm256_fmadd_ps(we, Q.e[i], R.e[i]) : _mm256_mul_ps(we, Q.e[i]);
                R.o[i] = n ? _mm256_fmadd_ps(wo, Q.o[i], R.o[i]) : _mm256_mul_ps(wo, Q.o[i]);
            }
            if (n && !(flag & 4)) break;
        }
    }
    skin_columns(M, &R);
    if (normals) {
#define P(p, i, q, j) _mm_fmsub_ps(p(i), q(j), _mm_mul_ps(p(j), q(i)))    /* p[i] q[j] - p[j] q[i], the first product exact */
#define N(p, i, q, j) _mm_fnmadd_ps(p(j), q(i), _mm_mul_ps(p(i), q(j)))   /* the same, the second product exact */
        M->k[0][0] = N(Bb, 1, C, 2); M->k[0][1] = N(Bb, 2, C, 0); M->k[0][2] = P(Bb, 0, C, 1);
        M->k[1][0] = P(C, 1, A, 2);  M->k[1][1] = P(C, 2, A, 0);  M->k[1][2] = N(C, 0, A, 1);
        M->k[2][0] = P(A, 1, Bb, 2); M->k[2][1] = P(A, 2, Bb, 0); M->k[2][2] = N(A, 0, Bb, 1);
#undef P
#undef N
    }
#undef A
#undef Bb
#undef C
}

typedef struct { __m128 x, y, z; __m256 dx, dy, dz; } skin_out;
D4_INL void skin_read(const uint8_t* p, __m128* x, __m128* y, __m128* z, __m128* w, const int clamp)
{
    const __m128i a = d4_rq(p), b = d4_rq(p + 16), c = d4_rq(p + 32), d = d4_rq(p + 48);
    const __m128i l0 = _mm_unpacklo_epi32(a, b), l1 = _mm_unpacklo_epi32(c, d), h0 = _mm_unpackhi_epi32(a, b), h1 = _mm_unpackhi_epi32(c, d);
    *x = skin_fin4(_mm_unpacklo_epi64(l0, l1), clamp); *y = skin_fin4(_mm_unpackhi_epi64(l0, l1), clamp); *z = skin_fin4(_mm_unpacklo_epi64(h0, h1), clamp);
    *w = _mm_castsi128_ps(_mm_unpackhi_epi64(h0, h1));
}
D4_INL void skin_write(uint8_t* p, __m128 x, __m128 y, __m128 z, __m128 w)
{
    _MM_TRANSPOSE4_PS(x, y, z, w);
    d4_wq(p, _mm_castps_si128(x)); d4_wq(p + 16, _mm_castps_si128(y)); d4_wq(p + 32, _mm_castps_si128(z)); d4_wq(p + 48, _mm_castps_si128(w));
}
/* a value that is not finite: what the SPU would have read as the largest float */
D4_INL int skin_odd8(__m256 v) { return _mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpgt_epi32(_mm256_and_si256(_mm256_castps_si256(v), H8_I(0x7FFFFFFF)), H8_I(0x7F7FFFFF)))); }
D4_INL int skin_odd4(__m128 v) { return _mm_movemask_ps(_mm_castsi128_ps(_mm_cmpgt_epi32(_mm_and_si128(_mm_castps_si128(v), _mm_set1_epi32(0x7FFFFFFF)), _mm_set1_epi32(0x7F7FFFFF)))); }

/* one group. Returns 0, nothing stored, when a float that is not finite took part (then again with clamp = 1) */
D4_INL int skin_group(skin_mats* M, skin_in* S, uint32_t code, uint8_t* pos, uint8_t* nrm, uint8_t* tan, int last, const int normals, const int clamp)
{
    if (code) skin_matrices(M, S, code, normals, clamp);
    __m128 x, y, z, w; skin_read(pos, &x, &y, &z, &w, clamp);
#define ROW(i) _mm_fmadd_ps(M->r[i][1], y, _mm_fmadd_ps(M->r[i][2], z, _mm_fmadd_ps(M->r[i][0], x, M->r[i][3])))
    const __m128 X = ROW(0), Y = ROW(1), Z = ROW(2);
#undef ROW
    if (!clamp && __builtin_expect(skin_odd4(X) | skin_odd4(Y) | skin_odd4(Z), 0)) return 0;
    /* the lifted code leaves other values in the unused w of the positions */
    const __m128 ww = _mm_setr_ps(d4_l0(_mm_shuffle_ps(X, X, 0xFF)), d4_l0(_mm_shuffle_ps(Y, Y, 0xFF)), d4_l0(Y), 0.0f);
    if (!normals) { skin_write(pos, X, Y, Z, last ? ww : Z); return 1; }
    /* tangents in the low halves, normals in the high ones: the same sums with other factors */
    __m128 tx, ty, tz, tw, nx, ny, nz, nw;
    skin_read(tan, &tx, &ty, &tz, &tw, clamp); skin_read(nrm, &nx, &ny, &nz, &nw, clamp);
    const __m256 ix = _mm256_set_m128(nx, tx), iy = _mm256_set_m128(ny, ty), iz = _mm256_set_m128(nz, tz);
#define ROW(i) _mm256_fmadd_ps(iy, _mm256_set_m128(M->k[i][1], M->r[i][1]), _mm256_fmadd_ps(ix, _mm256_set_m128(M->k[i][0], M->r[i][0]), _mm256_mul_ps(iz, _mm256_set_m128(M->k[i][2], M->r[i][2]))))
    const __m256 ox = ROW(0), oy = ROW(1), oz = ROW(2);
#undef ROW
    const __m256 q = _mm256_fmadd_ps(oz, oz, _mm256_fmadd_ps(oy, oy, _mm256_mul_ps(ox, ox)));
    if (!clamp && __builtin_expect(skin_odd8(q), 0)) return 0;
    const __m256 e = h8_rsqrt_est(q), ux = _mm256_mul_ps(ox, e), uy = _mm256_mul_ps(oy, e), uz = _mm256_mul_ps(oz, e);
    skin_write(pos, X, Y, Z, ww);
    skin_write(tan, _mm256_castps256_ps128(ux), _mm256_castps256_ps128(uy), _mm256_castps256_ps128(uz), tw);
    skin_write(nrm, _mm256_extractf128_ps(ux, 1), _mm256_extractf128_ps(uy, 1), _mm256_extractf128_ps(uz, 1), nw);
    return 1;
}
static __attribute__((noinline, cold)) void skin_group_odd(skin_mats* M, skin_in* S, uint32_t code, uint8_t* pos, uint8_t* nrm, uint8_t* tan, int last, int normals)
{
    skin_group(M, S, code, pos, nrm, tan, last, normals, 1);
}

D4_INL void skin_run(spu_context* ctx, const int normals)
{
    uint8_t* ls = ctx->ls;
#define R(i) (ctx->gpr[i]._u32[0] & SPU_LS_MASK)
    if (__builtin_expect(!s_h8_ready, 0)) h8_init();
    { const u128 link = ctx->gpr[0]; uint8_t* p = ls + ((R(1) + 16) & SPU_LS_MASK & ~15u); for (int i = 0; i < 4; i++) { const uint32_t b = __builtin_bswap32(link._u32[i]); memcpy(p + i * 4, &b, 4); } }
    skin_in S = { ls + R(3), ls + R(4), ls + R(5), ls + R(6) };
    const uint8_t* codes = ls + R(7); uint8_t *pos = ls + R(8), *nrm = ls + R(9), *tan = ls + R(10);
    const uint8_t* const top = ls + SPU_LS_SIZE - 64;
    skin_mats M; memset(&M, 0, sizeof M);
    for (; pos <= top; pos += 64, nrm += 64, tan += 64) {
        const uint32_t code = *codes++ & 15;
        if (code >= 8 && code != 10) break;
        const int last = (*codes & 15) >= 8 && (*codes & 15) != 10;
        const skin_in was = S;
        if (__builtin_expect(!skin_group(&M, &S, code, pos, nrm, tan, last, normals, 0), 0)) { S = was; skin_group_odd(&M, &S, code, pos, nrm, tan, last, normals); }
    }
#undef R
}
static void nat_hand_2e6a_skin1(spu_context* ctx) { skin_run(ctx, 0); }
static void nat_hand_2e6a_skin3(spu_context* ctx) { skin_run(ctx, 1); }
