/* local: the joint-chain solver of the animation job (plugin wwsplug04, LS 0x2900..0x3C7C with its helpers), by hand.
 *
 * Moves a chain of joints (cables, cloth strips, tails) one frame on, in G.steps small steps. Every joint has a position
 * and a speed kept from the frame before. In a step a joint is pulled back towards its rest direction, braked, moved,
 * put back at its distance from the joint before, held inside its two angle ranges, its largest turn and its limit (a
 * plane, or a ball), and then its frame is turned to match, which places the next joint.
 *
 *   r3 G: 0x00 world matrix  0x40 pull  0x50 end of the last joint  0x60 steps, stiffness, damping, drag
 *         0x70 largest turn, frame time, joints
 *   r4 P: 128 bytes a joint: 0x00 rest matrix  0x40 rest offset  0x50 0x60 lowest / highest angles (y, z)
 *         0x70 bone, parent bone, limit (-1: none), keep the parent's scale
 *   r5 limits, 28 bytes: plane, kind (0 plane, 1 ball), bone, side
 *   r6 S: start point, then position and speed of every joint        r7 H: 0x00 poses (scale, turn, place)  0x10 bones - 64 */
#pragma once
#include "../jobmod_153e826b5ad3_e64E0/lightning.h"

typedef __m128 cv;
typedef struct { cv x, y, z, t; } cm;      /* a matrix: axes and place */

D4_INL cv   cv_w(cv v, cv w)               { return _mm_blend_ps(v, w, 8); }                                  /* v.xyz, w.w */
D4_INL cv   cv_xyz(cv v)                   { return _mm_blend_ps(v, _mm_setzero_ps(), 8); }
D4_INL cv   cv_neg(cv v)                   { return _mm_xor_ps(v, _mm_castsi128_ps(_mm_set1_epi32((int)0x80000000u))); }
D4_INL cv   cv_hi(cv a, cv b)              { return _mm_unpacklo_ps(a, b); }
D4_INL cv   cv_lo(cv a, cv b)              { return _mm_unpackhi_ps(a, b); }
D4_INL cv   cv_turn(cv x, cv y, cv z, cv v) { return _mm_fmadd_ps(z, lt_sp(v, 2), _mm_fmadd_ps(y, lt_sp(v, 1), _mm_mul_ps(x, lt_sp(v, 0)))); }
D4_INL cv   cv_rot(const cm* m, cv v)      { return cv_turn(m->x, m->y, m->z, v); }
D4_INL float cv_rcp_est(float x)
{
    const uint32_t b = d4_u(x), e = b >> 23 & 0xFFu;
    if (__builtin_expect(e - 1 > 238, 0)) return d4_rcp_est(x);
    const uint32_t i = b >> 18 & 31;
    const float f = d4_fnms(s_lt.rcp1[i], d4_mul(d4_flt((int32_t)(b & 0x7FFFFu)), 1.0f / 524288.0f), s_lt.rcp0[i]);
    return d4_f((d4_u(f) + ((127u - e) << 23)) | (b & 0x80000000u));
}
D4_INL float cv_rsqrt_est(float x)
{
    const uint32_t b = d4_u(x), ex = b >> 23 & 0xFFu;
    if (__builtin_expect((b >> 23) - 1 > 253, 0)) return d4_fi(b, (ex == 0 ? 0xFFu : 190u - (ex + 1) / 2) << 23 | (spu_frsqest_fraction_lut[b >> 18 & 0x3F] & 0x7FFFFFu));
    const uint32_t i = b >> 18 & 63;
    const float f = d4_fnms(s_lt.rsq1[i], d4_mul(d4_flt((int32_t)(b & 0x7FFFFu)), 1.0f / 524288.0f), s_lt.rsq0[i]);
    return d4_f(d4_u(f) + ((63u - (ex + 1) / 2) << 23));
}
#define CV_1P d4_f(0x3F800001u)            /* 1 + 2^-23 */
D4_INL float cv_sqrt(float x)              { const float e = cv_rsqrt_est(x), r = d4_mul(e, x); return d4_fma(d4_fnms(e, r, CV_1P), d4_mul(r, 0.5f), r); }
D4_INL cv   cv_unit(cv v)                  { return _mm_mul_ps(v, d4_sp(lt_rsqrt(lt_dot(v, v)))); }

/* a bone (axes as rows, 1 / scale^2 behind them) -> its inverse's axes */
D4_INL cm cm_bone(const uint8_t* p)
{
    const cv a = lt_rv(p), b = lt_rv(p + 16), c = lt_rv(p + 32), s = lt_rv(p + 48), w = _mm_setr_ps(0, 0, 0, 1);
    const cv ach = cv_hi(a, c), acl = cv_lo(a, c), bh = cv_hi(b, w), bl = cv_lo(b, w);
    cm m = { _mm_mul_ps(cv_hi(ach, bh), lt_sp(s, 0)), _mm_mul_ps(cv_lo(ach, bh), lt_sp(s, 1)), _mm_mul_ps(cv_hi(acl, bl), lt_sp(s, 2)), cv_lo(acl, bl) };
    return m;
}
/* 1 / the matrix with axes x, y, z: the cofactors, turned, over the determinant (t: the determinant part, for places) */
typedef struct { cv x, y, z, k; } cm_cof;
D4_INL cm_cof cm_cofactors(cv x, cv y, cv z)
{
    const cv xy = lt_cross(x, y), zx = lt_cross(z, x), yz = lt_cross(y, z), o = _mm_setzero_ps();
    const cv ah = cv_hi(yz, xy), al = cv_lo(yz, xy), bh = cv_hi(zx, o), bl = cv_lo(zx, o);
    cm_cof c = { cv_hi(ah, bh), cv_lo(ah, bh), cv_hi(al, bl), cv_xyz(d4_sp(lt_rcp(lt_dot(xy, z)))) };
    return c;
}
D4_INL cm cm_inverse3(cv x, cv y, cv z)
{
    const cm_cof c = cm_cofactors(x, y, z);
    cm r = { _mm_mul_ps(c.x, c.k), _mm_mul_ps(c.y, c.k), _mm_mul_ps(c.z, c.k), _mm_setzero_ps() };
    return r;
}
D4_INL cm cm_inverse(cv x, cv y, cv z, cv t)
{
    const cm_cof c = cm_cofactors(x, y, z);
    cm r = { _mm_mul_ps(c.x, c.k), _mm_mul_ps(c.y, c.k), _mm_mul_ps(c.z, c.k), _mm_fmadd_ps(cv_turn(c.x, c.y, c.z, cv_neg(t)), c.k, _mm_setr_ps(0, 0, 0, 1)) };
    return r;
}

/* ---- angles ---- */
D4_INL float ch_atan2(float y, float x)
{
    const float e = cv_rcp_est(x), q0 = d4_mul(y, e), q = d4_fma(d4_fnms(x, e, CV_1P), q0, q0);
    const int big = d4_abs(q) > 1.0f;
    float t = q, add = 0.0f;
    if (big) { const float r = cv_rcp_est(q); t = d4_neg(d4_fma(d4_fnms(q, r, CV_1P), r, r)); add = d4_f((d4_u(q) & 0x80000000u) | 0x3FC90FDAu); }
    const float t2 = d4_mul(t, t), t4 = d4_mul(t2, t2), t3 = d4_mul(t2, t), t9 = d4_mul(d4_mul(t4, t4), t);
    const float a = d4_fma(d4_fma(d4_fma(d4_fma(t2, d4_f(0x3B3BD74Au), d4_f(0xBC846E02u)), t2, d4_f(0x3D2FC1FEu)), t2, d4_f(0xBD9A3174u)), t2, d4_f(0x3DDA3D83u));
    const float b = d4_fma(d4_fma(t2, d4_f(0xBE117FC7u), d4_f(0x3E4CBBE5u)), t2, d4_f(0xBEAAAA6Cu));
    const float r = d4_fma(a, t9, d4_fma(b, t3, d4_add(t, add)));
    return 0.0f > x ? d4_add(d4_f(0.0f > y ? 0xC0490FDAu : 0x40490FDAu), r) : r;
}
/* a direction's two angles: around z, and up from the xy plane */
D4_INL void ch_angles(cv v, float* yaw, float* pitch)
{
    const float x = d4_lane(v, 0), y = d4_lane(v, 1), z = d4_lane(v, 2);
    const float q = d4_add(d4_mul(x, x), d4_mul(y, y)), l = q > LT_TINY ? d4_mul(lt_rsqrt(q), q) : 0.0f;
    *yaw = ch_atan2(y, x); *pitch = ch_atan2(z, l);
}
D4_INL void ch_sincos(float x, float* sn, float* cs)
{
    const float f = d4_mul(d4_add(x, d4_f(0x3FC90FDAu)), d4_f(0x3EA2F983u));
    const int32_t k = (int32_t)((uint32_t)lt_int(f) - (0.0f > f));
    float a = d4_fma(d4_flt(k), d4_f(0xC0490FDAu), x);
    if (k & 1) a = d4_neg(a);
    const float a2 = d4_mul(a, a), a3 = d4_mul(a, a2), a5 = d4_mul(a2, a3), a7 = d4_mul(a2, a5);
    float s = d4_fma(a7, d4_mul(a2, d4_f(0x362E9C13u)), d4_fma(a7, d4_f(0xB94FB21Fu), d4_fma(a5, d4_f(0x3C08873Du), d4_fma(a3, d4_f(0xBE2AAAA3u), a))));
    s = s > 1.0f ? 1.0f : s; s = -1.0f > s ? -1.0f : s;
    const float c = cv_sqrt(d4_fnms(s, s, 1.0f));
    *sn = s; *cs = k & 1 ? d4_neg(c) : c;
}
D4_INL float ch_acos(float c)
{
    const float a = d4_abs(c), a2 = d4_mul(a, a);
    const float p = d4_fma(d4_fma(d4_fma(a, d4_f(0xBAA57A2Cu), d4_f(0x3BDA90C5u)), a, d4_f(0xBC8BFC66u)), a, d4_f(0x3CFD10F8u));
    const float q = d4_fma(d4_fma(d4_fma(a, d4_f(0xBD4D8392u), d4_f(0x3DB63A9Eu)), a, d4_f(0xBE5BBFCAu)), a, d4_f(0x3FC90FDAu));
    const float r = cv_sqrt(d4_sub(1.0f, a)), w = d4_fma(p, d4_mul(a2, a2), q);
    return d4_u(c) >> 31 ? d4_fnms(r, w, d4_f(0x40490FDAu)) : d4_mul(r, w);
}

/* ---- directions ---- */
static cv ch_across(cv v)                  /* a unit vector at right angles to v */
{
    const float x = d4_lane(v, 0), y = d4_lane(v, 1), z = d4_lane(v, 2), ax = d4_abs(x), ay = d4_abs(y), az = d4_abs(z);
    cv u;
    if (ax > ay ? ay > az : ax > az) u = _mm_setr_ps(y, d4_neg(x), 0, 0);
    else if (ax > ay) u = _mm_setr_ps(z, 0, d4_neg(x), d4_neg(x));
    else u = _mm_setr_ps(0, z, d4_neg(y), d4_neg(y));
    return cv_unit(lt_cross(v, u));
}
D4_INL float ch_cos(cv a, cv b, float la, float lb)
{
    float c = d4_mul(lt_rcp(d4_mul(la, lb)), lt_dot(a, b));
    return c > 1.0f ? 1.0f : -1.0f > c ? -1.0f : c;
}
/* the angle between a and b, and (axis) what to turn a around to reach b */
D4_INL float ch_angle(cv a, cv b, cv* axis)
{
    const float lb = lt_len(b), la = lt_len(a);
    if (LT_1E4 > lb || LT_1E4 > la) { if (axis) *axis = _mm_setr_ps(1, 0, 0, 0); return 0.0f; }
    if (axis) {
        const cv n = lt_cross(a, b); const float l = lt_len(n);
        *axis = l > d4_f(0x322BCC77u) ? _mm_mul_ps(d4_sp(lt_rcp(l)), n) : ch_across(a);
    }
    return ch_acos(ch_cos(a, b, la, lb));
}
/* the turn that takes a to b */
D4_INL cm ch_between(cv a, cv b)
{
    const cv o = _mm_setzero_ps(), last = _mm_setr_ps(0, 0, 0, 1);
    const float lb = lt_len(b), la = lt_len(a);
    if (LT_1E4 > lb || LT_1E4 > la) { cm m = { _mm_setr_ps(1, 0, 0, 0), _mm_setr_ps(0, 1, 0, 0), _mm_setr_ps(0, 0, 1, 0), last }; return m; }
    const cv n = lt_cross(a, b); const float l = lt_len(n);
    const cv u = l > LT_1E4 ? _mm_mul_ps(d4_sp(lt_rcp(l)), n) : ch_across(a);
    const float c = ch_cos(a, b, la, lb), q = d4_fnms(c, c, 1.0f), s = q > LT_TINY ? d4_mul(lt_rsqrt(q), q) : 0.0f;
    const cv su = _mm_mul_ps(d4_sp(s), u), ku = _mm_mul_ps(d4_sp(d4_sub(1.0f, c)), u), nu = cv_neg(su), cc = d4_sp(c);
    /* 0 sz -sy | -sz 0 sx | sy -sx 0 */
    const cv px = _mm_blend_ps(_mm_shuffle_ps(su, nu, _MM_SHUFFLE(1, 1, 2, 2)), o, 9), py = _mm_blend_ps(_mm_shuffle_ps(nu, su, _MM_SHUFFLE(0, 0, 2, 2)), o, 10);
    const cv pz = _mm_blend_ps(_mm_shuffle_ps(_mm_unpacklo_ps(su, nu), o, _MM_SHUFFLE(0, 0, 1, 2)), o, 12);
    cm m = { cv_xyz(_mm_add_ps(_mm_fmadd_ps(lt_sp(u, 0), ku, _mm_blend_ps(o, cc, 1)), px)),
             cv_xyz(_mm_add_ps(_mm_fmadd_ps(lt_sp(u, 1), ku, _mm_blend_ps(o, cc, 2)), py)),
             cv_xyz(_mm_add_ps(_mm_fmadd_ps(lt_sp(u, 2), ku, _mm_blend_ps(o, cc, 4)), pz)), last };
    return m;
}
/* v turned around an axis */
static cv ch_spin(cv axis, float ang, cv v)
{
    const float f = d4_mul(ang, d4_f(0x3F22F983u));
    const int32_t k = lt_int(d4_add(f, d4_f((d4_u(f) & 0x80000000u) | 0x3F000000u)));
    const float n = d4_flt(k), a = d4_fnms(n, d4_f(0x33A22168u), d4_fnms(n, d4_f(0x3FC90FD9u), ang)), a2 = d4_mul(a, a);
    const float co = d4_fma(d4_fma(d4_fma(a2, d4_f(0xBAB24992u), d4_f(0x3D2AA035u)), a2, d4_f(0xBEFFFFDFu)), a2, 1.0f);
    const float si = d4_fma(d4_fma(d4_fma(a2, d4_f(0xB94C8C6Du), d4_f(0x3C088342u)), a2, d4_f(0xBE2AAAA1u)), d4_mul(a2, a), a);
    float sn = k & 1 ? co : si, cs = k & 1 ? si : co;
    if (k & 2) sn = d4_neg(sn);
    if ((k + 1) & 2) cs = d4_neg(cs);
    const cv u = cv_xyz(axis), s = _mm_mul_ps(u, d4_sp(sn)), g = cv_neg(s), c = d4_sp(cs), k1 = d4_sp(d4_sub(1.0f, cs));
    const cv px = cv_xyz(_mm_blend_ps(_mm_shuffle_ps(s, g, _MM_SHUFFLE(0, 1, 2, 0)), c, 1));                                           /* c sz -sy */
    const cv py = cv_xyz(_mm_blend_ps(_mm_shuffle_ps(g, s, _MM_SHUFFLE(0, 0, 0, 2)), c, 2));                                           /* -sz c sx */
    const cv pz = cv_xyz(_mm_blend_ps(_mm_shuffle_ps(_mm_unpacklo_ps(s, g), s, _MM_SHUFFLE(0, 0, 1, 2)), c, 4));                       /* sy -sx c */
    return cv_turn(_mm_fmadd_ps(_mm_mul_ps(u, lt_sp(u, 0)), k1, px), _mm_fmadd_ps(_mm_mul_ps(u, lt_sp(u, 1)), k1, py), _mm_fmadd_ps(_mm_mul_ps(u, lt_sp(u, 2)), k1, pz), v);
}
/* the turn of a frame with unit axes a, b, c, as a quaternion */
D4_INL cv ch_quat(cv a, cv b, cv c)
{
    const float ax = d4_lane(a, 0), by = d4_lane(b, 1), cz = d4_lane(c, 2), tr = d4_add(d4_add(ax, by), cz);
    if (tr > 0.0f) {
        const float s = cv_sqrt(d4_add(tr, 1.0f)), e = cv_rcp_est(s), h = d4_mul(e, 0.5f), k = d4_fma(d4_fnms(h, s, 0.5f), e, h);
        return _mm_setr_ps(d4_mul(d4_sub(d4_lane(b, 2), d4_lane(c, 1)), k), d4_mul(d4_sub(d4_lane(c, 0), d4_lane(a, 2)), k),
                           d4_mul(d4_sub(d4_lane(a, 1), d4_lane(b, 0)), k), d4_mul(s, 0.5f));
    }
    SPU_ALIGN16 float m[3][4], q[4]; _mm_store_ps(m[0], a); _mm_store_ps(m[1], b); _mm_store_ps(m[2], c);
    int i = by > ax; if (cz > m[i][i]) i = 2;
    const int j = i == 2 ? 0 : i + 1, l = j == 2 ? 0 : j + 1;
    const float s = cv_sqrt(d4_add(d4_sub(m[i][i], d4_add(m[j][j], m[l][l])), 1.0f)), e = cv_rcp_est(s), h = d4_mul(e, 0.5f);
    const float k = s == 0.0f ? s : d4_fma(d4_fnms(h, s, 0.5f), e, h);
    q[i] = d4_mul(s, 0.5f); q[3] = d4_mul(d4_sub(m[j][l], m[l][j]), k);
    q[j] = d4_mul(d4_add(m[i][j], m[j][i]), k); q[l] = d4_mul(d4_add(m[i][l], m[l][i]), k);
    return _mm_load_ps(q);
}

/* ---- the plane limit ---- */
/* the line a -> b and the ball s (radius in w): where it leaves the ball, in parts of b - a; 0 when it misses */
static int ch_ball(cv a, cv b, cv s, float* t)
{
    const cv as = _mm_sub_ps(a, s), ab = _mm_sub_ps(b, a);
    const float r = _mm_cvtss_f32(_mm_shuffle_ps(s, s, 0xFF)), l = lt_dot(ab, ab), h = lt_dot(ab, as);
    const float disc = _mm_cvtss_f32(_mm_fmsub_ss(_mm_set_ss(h), _mm_set_ss(h), _mm_set_ss(d4_mul(l, d4_fnms(r, r, lt_dot(as, as))))));
    const float root = disc > LT_TINY ? d4_mul(lt_rsqrt(disc), disc) : 0.0f;
    *t = d4_mul(lt_rcp(l), d4_sub(root, h));
    return !(LT_1E4 > l) && !(0.0f > disc);
}
#define CH_U32(p) d4_r32(p)
static cv ch_plane(const uint8_t* bones, const uint8_t* lim, const cm* G, cv from, cv cur)
{
    const cm k = cm_bone(bones + (CH_U32(lim + 20) << 6));
    const cv X = cv_rot(G, k.x), Y = cv_rot(G, k.y), Z = cv_rot(G, k.z), T = _mm_add_ps(cv_rot(G, k.t), G->t);
    const cm in = cm_inverse(X, Y, Z, T);
    const cv lc = _mm_add_ps(cv_rot(&in, cur), in.t), lf = _mm_add_ps(cv_rot(&in, from), in.t);
    const float px = d4_rf(lim), py = d4_rf(lim + 4), pz = d4_rf(lim + 8), pw = d4_rf(lim + 12);
    const cv pl = _mm_setr_ps(px, py, pz, pw);
    const float dc = d4_sub(lt_dot(pl, lc), pw), df = d4_sub(lt_dot(pl, lf), pw);
    if ((0.0f > dc) == (0.0f > df) || LT_1E4 > d4_abs(d4_sub(df, dc))) return cur;                  /* stayed on its side */
    const int side = lim[24];
    if (side != (0.0f > df)) return cur;                                                             /* comes from the free side */
    const cv off = _mm_mul_ps(pl, d4_sp(d4_f(side ? 0xBA83126Fu : 0x3A83126Fu)));
    const cv A = _mm_add_ps(cv_turn(X, Y, Z, _mm_add_ps(_mm_fnmadd_ps(d4_sp(df), pl, lf), off)), T);
    const cv B = _mm_add_ps(cv_turn(X, Y, Z, _mm_add_ps(_mm_fnmadd_ps(d4_sp(dc), pl, lc), off)), T);
    const cv ball = cv_w(from, d4_sp(lt_len(_mm_sub_ps(from, cur))));                                /* keep the length */
    float t;
    if (ch_ball(A, B, ball, &t)) return _mm_fmadd_ps(d4_sp(t), _mm_sub_ps(B, A), A);
    const cv dir = LT_1E4 > d4_abs(d4_sub(pz, 0.0f)) ? _mm_setr_ps(d4_neg(py), px, 0, 0) : LT_1E4 > d4_abs(d4_sub(py, 0.0f)) ? _mm_setr_ps(d4_neg(pz), 0, px, 0) : _mm_setr_ps(0, d4_neg(pz), py, 0);
    const cv w = cv_turn(X, Y, Z, dir);
    ch_ball(A, _mm_add_ps(A, w), ball, &t);
    return _mm_fmadd_ps(d4_sp(t), w, A);
}

D4_INL float ch_clamp(float x, float lo, float hi) { return lo > x ? lo : x > hi ? hi : x; }
/* v by lanes times k, summed the way the original does (three products with zeros, for the sign of a zero) */
D4_INL cv ch_scale(cv k, cv v)
{
    const cv o = _mm_setzero_ps();
    return _mm_fmadd_ps(_mm_blend_ps(o, k, 4), lt_sp(v, 2), _mm_fmadd_ps(_mm_blend_ps(o, k, 2), lt_sp(v, 1), _mm_mul_ps(_mm_blend_ps(o, k, 1), lt_sp(v, 0))));
}

void wwsplug04_rc_spu_func_00001EE8(spu_context* ctx);

#define CH_FRAME 1936u
static __attribute__((noinline)) void nat_chain(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    s_spu_nat_void = 1;
    if (__builtin_expect(!s_lt_ready, 0)) lt_init();
#define A(x) (ls + ((x) & 0x3FFF0u))       /* a quad */
#define W(x) (ls + ((x) & 0x3FFFCu))       /* a word */
    const uint32_t aG = ctx->gpr[3]._u32[0], aP0 = ctx->gpr[4]._u32[0], aL = ctx->gpr[5]._u32[0], aS = ctx->gpr[6]._u32[0], aH = ctx->gpr[7]._u32[0];
    const u128 link = ctx->gpr[0]; const uint32_t sp = ctx->gpr[1]._u32[0] - CH_FRAME, rd = g_spu_frag_delta;
    const uint32_t aB = CH_U32(W(aH + 16)) + 64, aQ = CH_U32(W(aH));
    const cv one = _mm_set1_ps(1.0f), o = _mm_setzero_ps();
    const cm G = { lt_rv(A(aG)), lt_rv(A(aG + 16)), lt_rv(A(aG + 32)), lt_rv(A(aG + 48)) };
    const cv pull = lt_rv(A(aG + 0x40)), lastend = lt_rv(A(aG + 0x50));
    const int32_t steps = (int32_t)CH_U32(A(aG + 0x60)), joints = (int32_t)CH_U32(A(aG + 0x70) + 8);
    const float stiff = d4_rf(A(aG + 0x60) + 4), damp = d4_rf(A(aG + 0x60) + 8), drag = d4_rf(A(aG + 0x60) + 12), maxturn = d4_rf(A(aG + 0x70)), dt = d4_rf(A(aG + 0x70) + 4);

    /* the frame the chain hangs from, in the world */
    const cm a = cm_bone(A(aB + (CH_U32(A(aP0 + 0x70) + 4) << 6))), b = cm_bone(A(aB + (CH_U32(A(aP0 + 0x70)) << 6)));
    const cm base = { cv_rot(&G, a.x), cv_rot(&G, a.y), cv_rot(&G, a.z), _mm_add_ps(cv_rot(&G, a.t), G.t) };
    const cv start = _mm_add_ps(cv_rot(&G, b.t), G.t), was = lt_rv(A(aS));
    d4_wq(A(aS), _mm_castps_si128(start));
    d4_wq(A(sp + CH_FRAME + 16), _mm_loadu_si128((const __m128i*)&link));   /* the return address, where the caller keeps room for it */
    if (steps <= 0) return;
    const cv startspeed = _mm_mul_ps(d4_sp(lt_rcp(dt)), _mm_sub_ps(start, was));
    const float fn = d4_flt(steps), fe = cv_rcp_est(fn), h0 = d4_mul(dt, fe), h = d4_fma(d4_fnms(h0, fn, dt), fe, h0);   /* dt / steps */
    const cv hh = d4_sp(h);
    const cv rest0 = cv_xyz(cv_turn(lt_rv(A(aP0)), lt_rv(A(aP0 + 16)), lt_rv(A(aP0 + 32)), cv_xyz(lt_rv(A(aP0 + 0x40)))));
    const cv startdir = cv_turn(cv_xyz(base.x), cv_xyz(base.y), cv_xyz(base.z), rest0);
    if (joints <= 0) return;
    const float kstiff = d4_mul(h, stiff);
    float kdamp = d4_mul(h, d4_neg(damp)), kdrag = d4_mul(h, d4_neg(drag));
    kdamp = -1.0f > kdamp ? -1.0f : kdamp; kdrag = -1.0f > kdrag ? -1.0f : kdrag;
    const cv keep = d4_sp(d4_add(1.0f, kdamp)), kdragv = d4_sp(kdrag), hpull = pull; (void)o;

    for (int32_t i = 0; i < steps; i++) {
        cv pos = _mm_fmadd_ps(startspeed, d4_sp(d4_mul(h, d4_flt(i + 1 - steps))), start), speed = startspeed, dir = startdir, end = lastend;
        cm T = base;
        uint32_t aP = aP0, aO = aS + 16;
        for (int32_t j = 0; j < joints; j++, aP += 128, aO += 32) {
            const uint8_t* const P = A(aP);
            const uint32_t bone = CH_U32(P + 0x70);
            uint8_t* const Q = A(aQ + bone * 48);
            const cm R = { lt_rv(P), lt_rv(P + 16), lt_rv(P + 32), lt_rv(P + 48) };
            const cv P4 = lt_rv(P + 0x40), place = lt_rv(Q + 32);
            const cm Ti = cm_inverse(T.x, T.y, T.z, T.t);
            const cv oldp = lt_rv(A(aO)), olds = lt_rv(A(aO + 16));

            /* pull towards the rest direction, brake, move */
            const cv d = _mm_sub_ps(oldp, pos), dv = _mm_sub_ps(olds, speed);
            cv axis; const float ang = ch_angle(d, dir, &axis);
            cv v = _mm_fmadd_ps(olds, keep, _mm_mul_ps(dv, kdragv));
            v = _mm_fmadd_ps(d4_sp(d4_mul(ang, kstiff)), lt_cross(axis, d), v);
            v = _mm_fmadd_ps(hpull, hh, v);
            const cv moved = _mm_fmadd_ps(hh, v, oldp);

            /* where the next joint sits in this one's frame */
            if (joints - 1 > j) {
                const cm n = cm_bone(A(aB + (CH_U32(P + 0xF0) << 6))), m = cm_bone(A(aB + (bone << 6)));
                const cv np = cv_w(_mm_add_ps(cv_rot(&G, n.t), G.t), one);
                const cm mi = cm_inverse(cv_rot(&G, m.x), cv_rot(&G, m.y), cv_rot(&G, m.z), _mm_add_ps(cv_rot(&G, m.t), G.t));
                end = cv_w(_mm_add_ps(cv_rot(&mi, np), mi.t), one);
            } else if (j > 0) {
                const cm n = cm_bone(A(aB + (CH_U32(P - 0x10) << 6))), m = cm_bone(A(aB + (bone << 6)));
                const cv e = cv_turn(cv_rot(&G, n.x), cv_rot(&G, n.y), cv_rot(&G, n.z), cv_xyz(end));
                const cm mi = cm_inverse3(cv_rot(&G, m.x), cv_rot(&G, m.y), cv_rot(&G, m.z));
                end = cv_turn(mi.x, mi.y, mi.z, cv_xyz(e));
            }

            /* back to its distance; the speed along the joint is the one of the joint before */
            const cv md = _mm_sub_ps(moved, pos); const float mq = lt_dot(md, md);
            const cv out = mq > LT_EPS ? _mm_mul_ps(md, d4_sp(lt_rsqrt(mq))) : _mm_setr_ps(1, 0, 0, 0), u = cv_xyz(out);
            const cv at = _mm_fmadd_ps(d4_sp(lt_len(end)), out, pos);
            v = _mm_fmadd_ps(u, d4_sp(lt_dot(speed, u)), _mm_fnmadd_ps(u, d4_sp(lt_dot(v, u)), v));

            /* the two angles, in the rest frame, against its own */
            const cm Ri = cm_inverse3(R.x, R.y, R.z);
            const cv l = cv_turn(Ri.x, Ri.y, Ri.z, _mm_sub_ps(_mm_add_ps(cv_rot(&Ti, at), Ti.t), place));
            float y1, p1, y0, p0, sy, cy, sq, cq; ch_angles(l, &y1, &p1); ch_angles(P4, &y0, &p0);
            const float yaw = d4_add(ch_clamp(d4_sub(y1, y0), d4_rf(P + 0x58), d4_rf(P + 0x68)), y0);
            const float pitch = d4_add(ch_clamp(d4_sub(p1, p0), d4_rf(P + 0x54), d4_rf(P + 0x64)), p0), len = lt_len(P4);
            ch_sincos(yaw, &sy, &cy); ch_sincos(pitch, &sq, &cq);
            const cv lv = _mm_setr_ps(d4_mul(d4_mul(cq, cy), len), d4_mul(len, d4_mul(cq, sy)), d4_mul(len, sq), 0);
            cv cur = _mm_add_ps(cv_rot(&T, _mm_add_ps(cv_rot(&R, lv), place)), T.t);

            /* not further than the largest turn from the direction before */
            cv nd = _mm_sub_ps(cur, pos);
            const float turn = ch_angle(nd, dir, NULL);
            if (turn > maxturn) { nd = ch_spin(out, d4_sub(turn, maxturn), cv_xyz(nd)); cur = _mm_add_ps(pos, nd); }
            const int32_t lim = (int32_t)CH_U32(P + 0x78);
            if (lim != -1) {
                const uint32_t aLim = aL + (uint32_t)lim * 28; const uint32_t kind = CH_U32(W(aLim + 16));
                if (kind == 0) cur = ch_plane(ls + (aB & 0x3FFFFu), ls + (aLim & 0x3FFFFu), &G, pos, cur);
                else if (kind == 1) {      /* a ball: the original's code */
                    u128 q; _mm_storeu_si128((__m128i*)&q, _mm_castps_si128(pos));
                    d4_wq(A(sp + 0x60), _mm_castps_si128(cur));
                    ctx->gpr[1]._u32[0] = sp; ctx->gpr[6] = q;
                    ctx->gpr[3]._u32[0] = aB; ctx->gpr[4]._u32[0] = aLim; ctx->gpr[5]._u32[0] = aG; ctx->gpr[7]._u32[0] = sp + 0x60;
                    ctx->gpr[0] = spu_link(0x3D70u + rd); g_spu_frag_delta = rd;
                    const int32_t si = (int32_t)ctx->image_id;
                    ctx->host_depth++; wwsplug04_rc_spu_func_00001EE8(ctx); spu_drain_call(ctx, 0x3D70u + rd); ctx->host_depth--; spu_img_restore(ctx, si);
                    g_spu_frag_delta = rd; ctx->gpr[0] = link; ctx->gpr[1]._u32[0] = sp + CH_FRAME;
                    cur = lt_rv(A(sp + 0x60));
                }
            }
            d4_wq(A(aO + 16), _mm_castps_si128(v)); d4_wq(A(aO), _mm_castps_si128(cur));

            /* turn the rest frame so that its offset points there: the joint's pose, and the frame of the next */
            const cm t = ch_between(cv_rot(&R, cv_xyz(P4)), _mm_sub_ps(_mm_add_ps(cv_rot(&Ti, cur), Ti.t), place));
            const cv ax = cv_unit(cv_rot(&t, R.x)), az = cv_unit(lt_cross(ax, cv_rot(&t, R.y))), ay = cv_unit(lt_cross(az, ax));
            const cv q = ch_quat(ax, ay, az);
            const cv ps = lt_rv(A(aQ + CH_U32(P + 0x74) * 48)), s = lt_rv(Q);
            d4_wq(Q + 16, _mm_castps_si128(q));
            const cv q2 = _mm_add_ps(q, q), qy = lt_yzx(q), qz = _mm_shuffle_ps(q, q, _MM_SHUFFLE(0, 1, 0, 2)), w2 = _mm_shuffle_ps(q2, q2, 0xFF);
            const cv m0 = _mm_fnmadd_ps(qz, w2, _mm_mul_ps(qy, q2));                                                                        /* xy - zw .. */
            const cv m1 = _mm_fnmadd_ps(qz, _mm_shuffle_ps(q2, q2, _MM_SHUFFLE(0, 1, 0, 2)), _mm_fnmadd_ps(qy, lt_yzx(q2), one));           /* 1 - yy - zz .. */
            const cv m2 = _mm_fmadd_ps(qz, q2, _mm_mul_ps(qy, w2));                                                                         /* zx + yw .. */
            const cv rx = cv_xyz(_mm_blend_ps(_mm_blend_ps(m2, m1, 1), m0, 4)), ry = cv_xyz(_mm_blend_ps(_mm_blend_ps(m1, m0, 1), m2, 4)), rz = cv_xyz(_mm_blend_ps(_mm_blend_ps(m0, m2, 1), m1, 4));
            const cv sx0 = _mm_blend_ps(o, s, 1), sy0 = _mm_blend_ps(o, s, 2), sz0 = _mm_blend_ps(o, s, 4);
            cv k = one;
            if (P[0x7C]) { SPU_ALIGN16 float f[4]; _mm_store_ps(f, ps); for (int c = 0; c < 3; c++) f[c] = lt_rcp(f[c]); k = _mm_load_ps(f); }   /* undo the parent's scale */
            const cv fx = ch_scale(k, cv_turn(rx, ry, rz, sx0)), fy = ch_scale(k, cv_turn(rx, ry, rz, sy0)), fz = ch_scale(k, cv_turn(rx, ry, rz, sz0));
            const cv pl = _mm_add_ps(o, place);
            const cm N = { cv_rot(&T, fx), cv_rot(&T, fy), cv_rot(&T, fz), _mm_add_ps(cv_rot(&T, pl), T.t) };
            T = N; pos = cur; speed = v; dir = nd;
        }
    }
#undef A
#undef W
}
