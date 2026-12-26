/* relay 15: which way the camera moved, worked out from the frame's objects (included by rsx_dlss.cpp, before cam_note).
 *
 * Every followed object of this frame is looked up in the last frame's list and the shift most of them agree on wins. That ran
 * on the command walker after every frame with two tables of 256 KB each and up to 64 x 1000 distance tests one by one
 * (0.10-0.18 ms a frame). Same result now with 32 KB tables that stay in the first cache and eight distance tests at a time.
 * Test: _bench/_t/relay15/camtest.cpp, against the old code. */
#pragma once
#include <math.h>
struct ObjT { uint64_t h; float t[3]; uint32_t n; };
struct ObjTab {   /* one frame's objects by hash */
    static const uint32_t N = 1u << 14, CAP = N / 2;   /* ~1500 objects are followed (s_obj_skip); more than CAP only in the first frames */
    alignas(64) uint16_t idx[N] = {};                  /* place in the list + 1 */
    ObjT list[CAP]; uint32_t n = 0;
    __forceinline uint32_t slot(uint64_t h) const
    {
        uint32_t i = (uint32_t)((h ^ (h >> 29)) & (N - 1));
        while (idx[i] && list[idx[i] - 1].h != h) i = (i + 1) & (N - 1);
        return i;
    }
    void add(const ObjT& o)
    {
        const uint32_t i = slot(o.h);
        if (idx[i]) { list[idx[i] - 1].n += o.n; return; }
        if (n >= CAP) return;
        list[n++] = o; idx[i] = (uint16_t)n;
    }
    void clear() { memset(idx, 0, sizeof idx); n = 0; }
};
struct CamMove { float d[3]; int ok; size_t agree, of; };   /* of = 0: too few objects to tell */

/* objects of `cur` within 0.5 cm of the shift c, among n of them */
static __forceinline __m256 cam_near(const float* x, const float* y, const float* z, const __m256* c, __m256 half, __m256 sign)
{
    const __m256 a = _mm256_andnot_ps(sign, _mm256_sub_ps(_mm256_loadu_ps(x), c[0]));
    const __m256 b = _mm256_andnot_ps(sign, _mm256_sub_ps(_mm256_loadu_ps(y), c[1]));
    const __m256 e = _mm256_andnot_ps(sign, _mm256_sub_ps(_mm256_loadu_ps(z), c[2]));
    return _mm256_and_ps(_mm256_and_ps(_mm256_cmp_ps(a, half, _CMP_LT_OQ), _mm256_cmp_ps(b, half, _CMP_LT_OQ)), _mm256_cmp_ps(e, half, _CMP_LT_OQ));
}
static CamMove cam_move(const ObjTab& cur, const ObjTab& prev)
{
    static float d[3][ObjTab::CAP + 8], s[3][1024 + 8];
    CamMove r = {{0, 0, 0}, 0, 0, 0}; size_t n = 0;
    for (uint32_t k = 0; k < cur.n; k++) {
        const ObjT& o = cur.list[k];
        if (o.n != 1) continue;                            /* instanced copies are ambiguous */
        const uint32_t i = prev.idx[prev.slot(o.h)]; if (!i) continue;
        const ObjT& q = prev.list[i - 1]; if (q.n != 1) continue;
        d[0][n] = q.t[0] - o.t[0]; d[1][n] = q.t[1] - o.t[1]; d[2][n] = q.t[2] - o.t[2]; n++;
    }
    if (n < 8) return r;
    /* 64 candidates against at most ~1000 objects: the winner must hold a third of them, so a sample finds it */
    const size_t ci = n / 64 + 1, cv = n / 1000 + 1; size_t nv = 0;
    for (size_t j = 0; j < n; j += cv, nv++) { s[0][nv] = d[0][j]; s[1][nv] = d[1][j]; s[2][nv] = d[2][j]; }
    for (size_t k = nv; k < ((nv + 7) & ~(size_t)7); k++) s[0][k] = s[1][k] = s[2][k] = NAN;   /* never near */
    const __m256 half = _mm256_set1_ps(0.5f), sign = _mm256_set1_ps(-0.0f); size_t bi = 0, bn = 0;
    for (size_t i = 0; i < n; i += ci) {
        const __m256 c[3] = { _mm256_set1_ps(d[0][i]), _mm256_set1_ps(d[1][i]), _mm256_set1_ps(d[2][i]) }; size_t m = 0;
        for (size_t j = 0; j < nv; j += 8) m += (size_t)__builtin_popcount((unsigned)_mm256_movemask_ps(cam_near(s[0] + j, s[1] + j, s[2] + j, c, half, sign)));
        if (m > bn) { bn = m; bi = i; }
        if (bn * 2 > nv) break;                            /* more than half: no other can have more */
    }
    r.agree = bn; r.of = nv;
    if (bn < 6 || bn * 3 < nv) return r;
    for (size_t k = n; k < ((n + 7) & ~(size_t)7); k++) d[0][k] = d[1][k] = d[2][k] = NAN;
    const __m256 c[3] = { _mm256_set1_ps(d[0][bi]), _mm256_set1_ps(d[1][bi]), _mm256_set1_ps(d[2][bi]) };
    double sum[3] = {0, 0, 0}; size_t m = 0;
    for (size_t j = 0; j < n; j += 8)
        for (unsigned b = (unsigned)_mm256_movemask_ps(cam_near(d[0] + j, d[1] + j, d[2] + j, c, half, sign)); b; b &= b - 1u) {
            const size_t e = j + (size_t)__builtin_ctz(b); sum[0] += d[0][e]; sum[1] += d[1][e]; sum[2] += d[2][e]; m++; }
    for (int k = 0; k < 3; k++) r.d[k] = (float)(sum[k] / (double)m);
    r.ok = 1; return r;
}
