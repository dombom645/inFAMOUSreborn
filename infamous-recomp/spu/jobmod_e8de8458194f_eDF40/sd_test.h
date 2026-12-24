/* local, offline only (SD_TEST with SPU_JOBREPLAY): entries made on the spot from what the loop fetched. */
#pragma once
static uint64_t s_sdt_flush; static uint32_t s_sdt_n = 1; static uint64_t s_sdt_cmp, s_sdt_bad, s_sdt_items;
static __attribute__((noinline, cold)) void sd_test_report(void)
{
    fprintf(stderr, "[SD_TEST] %u entries, %llu depth items of the area, %llu draws compared with their lists' values, %llu differ, %llu with a flush inside left out\n", s_sdt_n - 1, (unsigned long long)s_sdt_items, (unsigned long long)s_sdt_cmp, (unsigned long long)s_sdt_bad, (unsigned long long)s_sdt_flush);
}
/* the output buffer went out during the draw (0x10A18): its start is gone */
static __attribute__((noinline, cold)) int sd_test_flushed(const uint8_t* ls, uint32_t B, uint32_t P, uint32_t E) { const int f = d4_r32(ls + B + 4) != E || d4_r32(ls + B + 8) < P; s_sdt_flush += f; return f; }
/* the three blocks lie in local store: an entry for rec */
static __attribute__((noinline, cold)) void sd_test_enter(const uint8_t* ls, const e8_sd* s, uint32_t rec)
{
    static int once; if (!once) { once = 1; atexit(sd_test_report); }
    float m[16]; const uint8_t* const d = ls + 0x12840;
    sd_place(d, ls + 0x12810, ls + 0x127D0, m);
    const uint32_t voff = s->q13 + d4_r32(d + 56 + 8 * s->q7), ix = d4_r32(d + 0x50), n = 3 * d4_r16(d + 4);
    SdSlot* t = sd_find(rec);
    if (!t) { sd_ask(rec, NULL); t = sd_find(rec); if (!t) return; }
    if (t->idx && t->idx < SD_ENTS) { const SdEnt* e = &g_sd_ent[t->idx]; if (!memcmp(e->m, m, 64) && e->voff == voff && e->ix == (ix & 0x7FFFFFFFu) && e->ixdma == ((ix >> 31) | 16) && e->n == n && t->q7 == s->q7 && t->q13 == s->q13) return; }
    if (s_sdt_n >= SD_ENTS) return;
    SdEnt* e = &g_sd_ent[s_sdt_n]; memset(e, 0, sizeof *e); memcpy(e->m, m, 64); e->voff = voff; e->ix = ix & 0x7FFFFFFFu; e->ixdma = (ix >> 31) | 16; e->n = n; e->rec = rec;
    t->tri = n / 3; t->q7 = (uint8_t)s->q7; t->q13 = (uint8_t)s->q13; t->idx = s_sdt_n++;
}
/* SD_TEST=1: the normal draw wrote [p, end): the same as entry i says? Matrix, stream and index run, nothing else */
/* SD_TRACE: one line per difference. kinds: 1 matrix, 2 vertex stream, 4 index run, 8 other commands; how far the placed origin and the axes moved */
static __attribute__((noinline, cold)) void sd_test_trace(const uint8_t* ls, const SdEnt* e, uint32_t i, int kinds, uint32_t voff, uint32_t ix, uint32_t mx)
{
    float m[16]; sd_place(ls + 0x12840, ls + 0x12810, ls + 0x127D0, m); double d = 0, a = 0, q = 0;
    for (int k = 0; k < 3; k++) d += ((double)m[12 + k] - e->m[12 + k]) * ((double)m[12 + k] - e->m[12 + k]);
    for (int k = 0; k < 12; k++) if ((k & 3) != 3) { const double x = fabs((double)m[k] - e->m[k]); if (x > a) a = x; q += (double)e->m[k] * e->m[k]; }
    sd_trace("D %u %08X %u kinds %d dead %u moved %.6g axes %.6g scale %.4g at %.1f %.1f %.1f was %.1f %.1f %.1f stream %08X %08X index %08X %08X n %u same_m %d mx %u\n", g_sd_tick, e->rec, i, kinds, e->dead, sqrt(d), a, sqrt(q / 3),
        m[12], m[13], m[14], e->m[12], e->m[13], e->m[14], voff, e->voff, ix, e->ix, e->n, !memcmp(m, e->m, 64), mx);
}
static __attribute__((noinline, cold)) void sd_test_draw(const uint8_t* ls, uint32_t G, uint32_t D, uint32_t P0, uint32_t P1, uint32_t i)
{
    const SdEnt* e = &g_sd_ent[i]; const uint8_t* p = ls + P0; const uint8_t* const pe = ls + P1; int bad = 0, kinds = 0; uint32_t voff = 0, ix = 0, mx = 0;
    if (P1 < P0) return;   /* a flush in between: the start is gone */
    uint8_t w[80]; memcpy(w, ls + G + 112, 64); memcpy(w + 64, ls + G + 0xB0, 16);
    SdView v; __m128 o[4]; sd_view(&v, w); sd_mvp(&v, e->m, (ls[G + 1152 + 0x17] & ls[D] & 32) != 0, o);
    if (d4_r32(p) == 0x00441EFCu) { uint8_t r[64]; for (int k = 0; k < 4; k++) d4_wq(r + 16 * k, _mm_castps_si128(o[k])); kinds |= d4_r32(p + 4) != 0x100 || memcmp(p + 8, r, 64); mx = 1; p += 72; }
    if (d4_r32(p) == 0x00041680u) { voff = d4_r32(p + 4); if (voff != e->voff) kinds |= 2; p += 8; }
    if (e->n) {
        ix = d4_r32(p + 4); bad |= d4_r32(p) != 0x0008181Cu || d4_r32(p + 4) != e->ix || d4_r32(p + 8) != e->ixdma || d4_r32(p + 12) != 0x00041808u || d4_r32(p + 16) != 5; p += 20;
        const uint32_t q = (e->n + 255) >> 8; bad |= d4_r32(p) != (q << 18 | 0x40001824u); p += 4 + 4 * q; bad |= d4_r32(p) != 0x00041808u || d4_r32(p + 4) != 0; p += 8;
    }
    bad |= p != pe; if (bad) kinds |= ix != e->ix ? 4 : 8;
    bad = kinds;
    if (bad && g_sd_trace) sd_test_trace(ls, e, i, kinds, voff, ix, mx);
    if (__atomic_add_fetch(&s_sdt_cmp, 1, __ATOMIC_RELAXED) % 2000000u == 0) sd_test_report();
    if (bad && s_sdt_bad++ < 10) { fprintf(stderr, "[SD_TEST] record %08X entry %u differs:", e->rec, i); for (const uint8_t* q = ls + P0; q < pe && q < ls + P0 + 160; q += 4) fprintf(stderr, " %08X", d4_r32(q)); fprintf(stderr, "\n"); }
}
/* SD_TEST=2, SD_TEST_OUT=<file>: per list number what the walker makes of it: the number, 4 rows, stream, index address, dma, count */
static __attribute__((noinline, cold)) void sd_test_put(const uint8_t* view, uint32_t v)
{
    static FILE* f; if (!f) { const char* e = getenv("SD_TEST_OUT"); if (!e || !*e || !(f = fopen(e, "wb"))) return; }
    const SdEnt* e = &g_sd_ent[v & ~SD_PULL]; SdView w; __m128 o[4]; sd_view(&w, view); sd_mvp(&w, e->m, (v & SD_PULL) != 0, o);
    uint32_t b[21]; b[0] = v; memcpy(b + 1, o, 64); b[17] = e->voff; b[18] = e->ix; b[19] = e->ixdma; b[20] = e->n; fwrite(b, 4, 21, f); fflush(f);
}

/* ---- the same for the draws of pd.h ---- */
static uint32_t s_pdt_n = 1; static uint64_t s_pdt_items, s_pdt_cmp, s_pdt_bad, s_pdt_rows, s_pdt_none; static uint64_t s_pdt_kind[PDR_N];
static __attribute__((noinline, cold)) void sd_test_pd_report(void)
{
    fprintf(stderr, "[PD_TEST] %u entries, %llu items of the area, %llu draws compared, %llu rows of constants, %llu matrix blocks the draw did not send, %llu DIFFER (world %llu mvp %llu inverse %llu eye %llu light %llu set %llu tint %llu b2 %llu b1 %llu)\n", s_pdt_n - 1,
        (unsigned long long)s_pdt_items, (unsigned long long)s_pdt_cmp, (unsigned long long)s_pdt_rows, (unsigned long long)s_pdt_none, (unsigned long long)s_pdt_bad, (unsigned long long)s_pdt_kind[0], (unsigned long long)s_pdt_kind[1], (unsigned long long)s_pdt_kind[2],
        (unsigned long long)s_pdt_kind[3], (unsigned long long)s_pdt_kind[4], (unsigned long long)s_pdt_kind[5], (unsigned long long)s_pdt_kind[6], (unsigned long long)s_pdt_kind[7], (unsigned long long)s_pdt_kind[8]);
}
static __attribute__((noinline, cold)) void sd_test_pd_enter(const uint8_t* ls, const e8_pd* s, uint32_t rec)
{
    static int once; if (!once) { once = 1; atexit(sd_test_pd_report); }
    if (rec & 15) return;
    s_pdt_items++;
    float m[16]; const uint8_t* const d = ls + 0x12840;
    sd_place(d, ls + 0x12810, ls + 0x127D0, m);
    const uint32_t ix = d4_r32(d + 0x50), n = 3 * d4_r16(d + 4); uint32_t v[3]; for (int k = 0; k < 3; k++) v[k] = d4_r32(d + 0x38 + 8 * k);
    PdSlot* const t = pd_find(rec | s->var, 1); if (!t || !n) return;
    if (t->idx && t->idx < PD_ENTS) { const PdEnt* e = &g_pd_ent[t->idx]; if (!memcmp(e->m, m, 64) && !memcmp(e->voff, v, 12) && e->ix == (ix & 0x7FFFFFFFu) && e->ixdma == ((ix >> 31) | 16) && e->n == n && t->sig == s->sig) return; }
    if (s_pdt_n >= PD_ENTS) return;
    PdEnt* const e = &g_pd_ent[s_pdt_n]; memset(e, 0, sizeof *e); memcpy(e->m, m, 64); memcpy(e->voff, v, 12); e->ix = ix & 0x7FFFFFFFu; e->ixdma = (ix >> 31) | 16; e->n = n; e->key = rec | s->var;
    e8_pd_fix(e); t->tri = n / 3; t->sig = s->sig; t->idx = s_pdt_n++;
}
/* the normal draw wrote [P0, P1): every constant, stream and index word as the entry says? */
static __attribute__((noinline, cold)) void sd_test_pd_draw(const uint8_t* ls, uint32_t G, uint32_t D, uint32_t P0, uint32_t P1, uint32_t i, const e8_pd* s)
{
    const PdEnt* const e = &g_pd_ent[i]; const uint8_t* p = ls + P0; const uint8_t* const pe = ls + P1; int bad = 0, kinds = 0; uint32_t got = 0;
    if (P1 < P0) return;
    uint8_t h[4 * PD_HEAD_WORDS], it[20]; PdHead H; uint16_t reg[PDR_N], rows[PDR_N]; float o[24][4], w[4];
    e8_pd_head(h, ls, G, s); pd_head(&H, h); e8_w32(it, i | ((ls[D] & s->pull) ? SD_PULL : 0)); memcpy(it + 4, ls + D, 4); memcpy(it + 8, ls + D + 0x14, 12);
    const uint32_t nb = e8_pd_rows(&H, e, it, reg, rows, o); const uint8_t* const q = h + PDH_Q; uint32_t want = 0, ns = 0, ni = 0;
    while (p < pe) {
        const uint32_t c = d4_r32(p), n = c >> 18 & 0x7FF, m = c & 0x1FFC, r = d4_r32(p + 4);
        if (m == 0x1EFC) {
            uint32_t b = 0; const float* v = o[0]; while (b < nb && reg[b] != r) v += 4 * rows[b++];
            if (b == nb || n != rows[b] * 4u + 1) { bad |= 1; break; }
            int kind = 0; for (int k = 0; k < PDR_N; k++) if ((h[PDH_REG + 2 * k] << 8 | h[PDH_REG + 2 * k + 1]) == r) kind = k;
            for (uint32_t k = 0; k < rows[b]; k++) { uint8_t x[16]; memcpy(w, v + 4 * k, 16); d4_wq(x, _mm_castps_si128(_mm_loadu_ps(w)));
                if (memcmp(x, p + 8 + 16 * k, kind == PDR_SET || kind == PDR_B2 ? 4 : 16)) kinds |= 1 << kind; s_pdt_rows++; }
            got |= 1u << b;
        } else if (m >= 0x1680 && m < 0x16C0 && n == 1) { int ok = 0; for (int k = 0; k < q[0]; k++) if (m == 0x1680u + 4u * q[1 + k]) ok |= r == q[13 + k] + e->voff[q[7 + k]]; if (!ok) bad |= 2; ns++; }
        else if (m == 0x181C) { if (n != 2 || r != e->ix || d4_r32(p + 8) != e->ixdma) bad |= 4; }
        else if (m == 0x1808) { if (r != 5 && r != 0) bad |= 8; }
        else if (m == 0x1824) { for (uint32_t k = 0; k < n; k++) { const uint32_t a = d4_r32(p + 4 + 4 * k); if ((a & 0xFFFFFF) != ni) bad |= 8; ni += (a >> 24) + 1; } }
        else if (m == 0x0330 || m == 0x0350) ;
        else bad |= 16;
        p += 4 + 4 * n;
    }
    if (p != pe || ni != e->n) bad |= 32;
    for (uint32_t b = 0; b < nb; b++) want |= 1u << b;
    if (want & ~got) { for (uint32_t b = 0; b < nb; b++) if (!(got >> b & 1)) { int kind = 0; for (int k = 0; k < PDR_N; k++) if ((h[PDH_REG + 2 * k] << 8 | h[PDH_REG + 2 * k + 1]) == reg[b]) kind = k; if (kind >= PDR_SET) bad |= 64; else s_pdt_none++; } }
    for (int k = 0; k < PDR_N; k++) if (kinds >> k & 1) s_pdt_kind[k]++;
    if ((bad || kinds) && g_sd_trace) { float m[16]; sd_place(ls + 0x12840, ls + 0x12810, ls + 0x127D0, m); double d = 0; for (int k = 0; k < 3; k++) d += ((double)m[12 + k] - e->m[12 + k]) * ((double)m[12 + k] - e->m[12 + k]);
        sd_trace("P %u %08X %u bad %d kinds %X dead %u moved %.6g at %.1f %.1f %.1f n %u was %u same_m %d\n", g_sd_tick, e->key, i, bad, kinds, e->dead, sqrt(d), m[12], m[13], m[14], ni, e->n, !memcmp(m, e->m, 64)); }
    if (__atomic_add_fetch(&s_pdt_cmp, 1, __ATOMIC_RELAXED) % 2000000u == 0) sd_test_pd_report();
    if ((bad || kinds) && s_pdt_bad++ < 10) { fprintf(stderr, "[PD_TEST] record %08X entry %u differs (%d, %X):", e->key, i, bad, kinds); for (const uint8_t* x = ls + P0; x < pe && x < ls + P0 + 640; x += 4) fprintf(stderr, " %08X", d4_r32(x)); fprintf(stderr, "\n"); }
}
/* SD_TEST=2, PD_TEST_OUT=<file>: per item what the walker makes of it: 1 + PDR_N words of blocks (register << 16 | rows), 19 rows, streams, index */
static __attribute__((noinline, cold)) void sd_test_pd_put(const uint8_t* head, const uint8_t* it)
{
    static FILE* f; if (!f) { const char* e = getenv("PD_TEST_OUT"); if (!e || !*e || !(f = fopen(e, "wb"))) return; }
    const uint32_t i = d4_r32(it) & ~SD_PULL; const PdEnt* const e = &g_pd_ent[i]; const uint8_t* const q = head + PDH_Q; PdHead H; pd_head(&H, head); uint16_t reg[PDR_N], rows[PDR_N]; float o[24][4]; uint32_t b[128]; memset(b, 0, sizeof b); memset(o, 0, sizeof o);
    const uint32_t nb = e8_pd_rows(&H, e, it, reg, rows, o); b[0] = d4_r32(it); b[1] = nb; for (uint32_t k = 0; k < nb; k++) b[2 + k] = (uint32_t)reg[k] << 16 | rows[k];
    memcpy(b + 12, o, 24 * 16); b[108] = q[0]; for (int k = 0; k < q[0]; k++) { b[109 + 2 * k] = 0x1680u + 4u * q[1 + k]; b[110 + 2 * k] = q[13 + k] + e->voff[q[7 + k]]; }
    b[121] = e->ix; b[122] = e->ixdma; b[123] = e->n; fwrite(b, 4, 128, f); fflush(f);
}
