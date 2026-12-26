/* relay 15: the command words OUTSIDE the chunks, written by hand (included by cellGcmSys.c, uses its walker state).
 *
 * The ring itself still carries ~28,000 packets / ~78,000 words a frame (vertex programs, their constants, the draws the PPU
 * writes). Every one of them went round the big loop of cellGcm_rsx_process_fifo_unlocked: a table lookup and a range test per word
 * for the chunk tracker, then ~90 comparisons in rsx_process_method. wf_outside takes packets for as long as they are of the
 * known kinds: one address lookup per page, constants and vertex program words as blocks, single registers through the
 * table of rsx_regop.h. Anything else (jumps, calls, flips, releases, waits, packets over a page end) ends it and goes the old way.
 * WALK_OUT=0 or LIVE_AB opt 8388608 = old. WALK_OUT_CHK=1 with WALK_REPLAY: every packet is also done the old way on copies and
 * compared: whole state and tracker. */
#include "rsx_regop.h"
static int s_wfo_chk = -1; static u8 s_wfo_cls[CP_NREG + 1]; static u16 s_wfo_next[CP_NREG + 1]; static int s_wfo = -1; static u64 s_wfo_n[4];
enum { WFO_OLD = 1, WFO_NOREC = 2 };

static __attribute__((noinline, cold)) int wfo_init(void)
{
    static const char* const dbg[] = { "TCONST_DBG", "SEQ_DBG", "LOAD_DBG", "RSX_TRACE", "TCONST_FIFO", "GCM_VAL_WATCH", "GCM_SUBCH7", "GCM_OBJDBG", "GCM_SUBCH_GATE",
        "RSX_LIVE_FEED_DBG", "RSX_MHIST", "IMM_MTRACE", "RTT_DUMP", "MVPDBG", "CLEAR_LOG", "GCM_RECDBG", "GCM_TC_FAST", "GCM_GEN_FAST", "RSX_PREDISPATCH", "GCM_DRAINDBG" };
    const char* e = getenv("WALK_OUT"); int v = !(e && *e == '0');
    for (size_t i = 0; i < sizeof dbg / sizeof dbg[0]; i++) if (getenv(dbg[i])) v = 0;
    if (rsx_live_draw_enabled() || rsx_draw_engine_enabled() || s_drp_on > 0 || s_cp_on <= 0) v = 0;
    { const char* c = getenv("WALK_OUT_CHK"); s_wfo_chk = c && *c == '1' && getenv("WALK_REPLAY"); }
    for (u32 i = 0; i < CP_NREG; i++) {
        const u32 m = i << 2; u8 c = 0;
        if ((m >= 0x0050u && m <= 0x006Cu) || (m >= 0x0100u && m <= 0x0110u) || (m >= 0x1D6Cu && m <= 0x1D74u) || m == 0x1800u) c |= WFO_OLD;
        if (cp_norec(m)) c |= WFO_NOREC;
        s_wfo_cls[i] = c;
    }
    u32 nx = CP_NREG;
    for (u32 i = CP_NREG; i-- > 0; ) { if (s_wfo_cls[i] & WFO_OLD) nx = i; s_wfo_next[i] = (u16)nx; }
    s_wfo_next[CP_NREG] = CP_NREG;
    s_wfo = v;
    fprintf(stderr, "[WALK_OUT] commands outside the chunks: %s (WALK_OUT)%c", v ? "by hand" : "old loop", 10);
    return v;
}
/* a block of constants, whole slots inside the bank: state and tracker */
static __forceinline void wfo_consts(rsx_state* st, u32 base, u32 n, const u8* p)
{
    u32* const dst = (u32*)&st->vertex_constants[0][0] + base; const u32 ix = CP_NREG + base, seg = s_cp_seg; u32 k = 0;
#ifdef GCM_TC_VEC_X86
    const __m256i sw = _mm256_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    const __m128i sw4 = _mm256_castsi256_si128(sw), sg4 = _mm_set1_epi32((int)seg); const __m256i sg = _mm256_set1_epi32((int)seg);
    for (; k + 8u <= n; k += 8u) {
        const __m256i v = _mm256_shuffle_epi8(_mm256_loadu_si256((const __m256i*)(p + 4u * k)), sw);
        _mm256_storeu_si256((__m256i*)(dst + k), v); _mm256_storeu_si256((__m256i*)(s_cp_val + ix + k), v);
        __m256i* const sp = (__m256i*)(s_cp_stamp + ix + k);
        u32 m = ~(u32)_mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpeq_epi32(_mm256_loadu_si256(sp), sg))) & 0xFFu;
        if (m) { _mm256_storeu_si256(sp, sg); for (; m; m &= m - 1u) s_cp_list[s_cp_nlist++] = ix + k + (u32)__builtin_ctz(m); }
    }
    if (k + 4u <= n) {
        const __m128i v = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(p + 4u * k)), sw4);
        _mm_storeu_si128((__m128i*)(dst + k), v); _mm_storeu_si128((__m128i*)(s_cp_val + ix + k), v);
        __m128i* const sp = (__m128i*)(s_cp_stamp + ix + k);
        u32 m = ~(u32)_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(_mm_loadu_si128(sp), sg4))) & 0xFu;
        if (m) { _mm_storeu_si128(sp, sg4); for (; m; m &= m - 1u) s_cp_list[s_cp_nlist++] = ix + k + (u32)__builtin_ctz(m); }
        k += 4u;
    }
#endif
    for (; k < n; k++) { const u32 d = gcm_read_be32_direct(p + 4u * k); dst[k] = d; s_cp_val[ix + k] = d; if (s_cp_stamp[ix + k] != seg) { s_cp_stamp[ix + k] = seg; s_cp_list[s_cp_nlist++] = ix + k; } }
    const u32 s0 = base >> 2, s1 = (base + n - 1u) >> 2;
    if (!st->vertex_constants_dirty) { st->vertex_constants_lo = s0; st->vertex_constants_hi = s1; st->vertex_constants_dirty = 1; }
    else { if (s0 < st->vertex_constants_lo) st->vertex_constants_lo = s0; if (s1 > st->vertex_constants_hi) st->vertex_constants_hi = s1; }
}
/* vertex program words: as rsx_process_method stores them one by one (every changed word counts g_rsx_vp_gen up) */
static __forceinline void wfo_vp(rsx_state* st, u32 n, const u8* p)
{
    extern volatile u32 g_rsx_vp_gen;
    const u32 w = st->vp_ucode_write; if (w + 4u > sizeof st->vp_ucode) return;
    const u32 room = (u32)(sizeof st->vp_ucode - w) / 4u; if (n > room) n = room;
    u32 k = 0, chg = 0; const u32 end = w + 4u * n;
    if (end > st->vp_ucode_bytes) {   /* longer than anything so far: words past the old end count as changed */
        for (; k < n; k++) { const u32 d = gcm_read_be32_direct(p + 4u * k); u32 o; memcpy(&o, &st->vp_ucode[w + 4u * k], 4); chg += o != d || w + 4u * k + 4u > st->vp_ucode_bytes; memcpy(&st->vp_ucode[w + 4u * k], &d, 4); }
        st->vp_ucode_bytes = end;
    } else {
#ifdef GCM_TC_VEC_X86
        const __m256i sw = _mm256_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
        for (; k + 8u <= n; k += 8u) {
            const __m256i v = _mm256_shuffle_epi8(_mm256_loadu_si256((const __m256i*)(p + 4u * k)), sw); __m256i* const o = (__m256i*)&st->vp_ucode[w + 4u * k];
            const u32 same = (u32)_mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpeq_epi32(v, _mm256_loadu_si256(o))));
            if (same != 0xFFu) { chg += (u32)__builtin_popcount(~same & 0xFFu); _mm256_storeu_si256(o, v); }
        }
#endif
        for (; k < n; k++) { const u32 d = gcm_read_be32_direct(p + 4u * k); u32 o; memcpy(&o, &st->vp_ucode[w + 4u * k], 4); if (o != d) { chg++; memcpy(&st->vp_ucode[w + 4u * k], &d, 4); } }
    }
    if (chg) { const u32 g = g_rsx_vp_gen + chg; g_rsx_vp_gen = g; st->vp_gen = g; }
    st->vp_ucode_write = end; st->vp_dirty = 1;
}
/* one packet of `count` words at p, all in reach, no WFO_OLD register among them */
static __forceinline void wfo_packet(rsx_state* st, u32 type, u32 a, u32 count, const u8* p, int dcoal)
{
    if (type == 0) {
        const u32 b = a + count;
        if (a >= (0x1EFCu >> 2) && b <= (0x1F80u >> 2)) {
            u32 ld = st->transform_constant_load, i0 = 0;
            if (a == (0x1EFCu >> 2)) { ld = gcm_read_be32_direct(p); cp_rec(a, ld); st->transform_constant_load = ld; i0 = 1; }
            if (__builtin_expect(ld < RSX_MAX_VERTEX_CONSTANTS, 1)) {
                const u32 base = ld * 4u + (a + i0 - (0x1F00u >> 2)); u32 n = count - i0;
                if (base >= RSX_MAX_VERTEX_CONSTANTS * 4u) return;
                if (n > RSX_MAX_VERTEX_CONSTANTS * 4u - base) n = RSX_MAX_VERTEX_CONSTANTS * 4u - base;
                if (n) wfo_consts(st, base, n, p + 4u * i0);
                return;
            }
            for (u32 i = i0; i < count; i++) { const u32 m = (a + i) << 2, d = gcm_read_be32_direct(p + 4u * i); cp_rec_word(m, d); rsx_process_method(st, m, d); }
            return;
        }
        if (a >= (0x0B80u >> 2) && b <= (0x0C00u >> 2)) { wfo_vp(st, count, p); return; }
    }
    for (u32 i = 0; i < count; i++) {
        const u32 r = type == 0 ? a + i : a, d = gcm_read_be32_direct(p + 4u * i);
        if (__builtin_expect(r >= (0x1F00u >> 2), 0)) { cp_rec_word(r << 2, d); rsx_reg_put(st, r, d); continue; }
        if (!(s_wfo_cls[r] & WFO_NOREC)) cp_rec(r, d);
        else if (r == (0x1824u >> 2) && type == 2 && dcoal && st->primitive_type == RSX_PRIMITIVE_TRIANGLES && (d >> 24) == 0xFFu && i + 1u < count) {   /* the pieces of one draw, as DCOAL */
            const u32 f0 = d & 0xFFFFFFu; u32 tot = 256u, last = 256u, j = i;
            while (j + 1u < count && last == 256u) {
                const u32 d2 = gcm_read_be32_direct(p + 4u * (j + 1u));
                if ((d2 & 0xFFFFFFu) != f0 + tot) break;
                last = (d2 >> 24) + 1u; tot += last; j++;
            }
            if (j > i) { rsx_draw_index_run(st, f0, tot); g_gcm_dcoal_runs++; g_gcm_dcoal_words += j - i + 1u; i = j; continue; }
        }
        rsx_reg_put(st, r, d);
    }
}
static __attribute__((noinline, cold)) int wfo_check(u32 type, u32 a, u32 count, const u8* p, u32 io, u32 w);
/* packets from s_fifo_getoff on; 0 = not even the first one was taken */
static __attribute__((noinline)) int wf_outside(rsx_state* st, u32 put)
{
    extern uint8_t* vm_base; extern volatile int g_abx, g_lab_on, g_lab_opt;
    if (__builtin_expect(s_wfo <= 0, 0)) { if (s_wfo == 0 || !wfo_init()) return 0; }
    if (__builtin_expect((g_abx & 0x102000) != 0 || (g_lab_on && g_lab_opt >= 0 && (g_lab_opt & 8388608)), 0)) return 0;
    const int dcoal = gcm_dcoal_active(); int n = 0;
    u32 io = s_fifo_getoff, pg = 0xFFFFFFFFu; const u8* pb = NULL;
    while (io != put && n < 65536) {
        if (__builtin_expect((io >> 20) != pg, 0)) { const u32 ea = gcm_io2ea(io); if (!ea) break; pg = io >> 20; pb = vm_base + (ea & 0xFFF00000u); }
        const u8* const h = pb + (io & 0xFFFFFu); const u32 w = gcm_read_be32_direct(h), type = w >> 29;
        if ((w & 0xA0000003u) || w == 0x00020000u || ((w >> 13) & 7u)) break;   /* only types 0 and 2 for the 3D object */
        const u32 count = (w >> 18) & 0x7FFu, a = (w & 0x1FFCu) >> 2;
        if (__builtin_expect(((io + 4u * count) >> 20) != pg, 0)) break;
        if (count) { const u32 b = type == 0 ? a + count - 1u : a; if (b >= CP_NREG || s_wfo_next[a] <= b) break; }
        if (n) {   /* the first one is noted by the caller */
            if (io < put) s_last_ring_off = io + 4u;
            s_tr_off[s_tr_i % GCM_TRACE_N] = io; s_tr_w[s_tr_i % GCM_TRACE_N] = w; s_tr_i++;
        }
        if (s_cpd_h != s_cpd_t && s_cp_nthr) cp_def_poll();
        if (count) {
            if (__builtin_expect(s_wfo_chk > 0, 0) && wfo_check(type, a, count, h + 4, io, w)) {}
            wfo_packet(st, type, a, count, h + 4, dcoal);
        }
        io += 4u + 4u * count; s_fifo_getoff = io; n++;
    }
    s_wfo_n[3] += (u32)n;
    return n;
}
/* WALK_OUT_CHK: the old way on copies of the state and the tracker, then the new way on others (not for packets that draw) */
static __attribute__((noinline, cold)) int wfo_check(u32 type, u32 a, u32 count, const u8* p, u32 io, u32 w)
{
    extern volatile u32 g_rsx_vp_gen;
    static rsx_state o, n; static u32 v0[CP_NIDX], s0[CP_NIDX], l0[CP_NIDX], v1[CP_NIDX], s1[CP_NIDX], l1[CP_NIDX]; static u32 bad;
    for (u32 i = 0; i < count; i++) { const u32 m = (type == 0 ? a + i : a) << 2; if (m == 0x1808u || m == 0x1814u || m == 0x1824u || m == 0x1D94u) { s_wfo_n[1]++; return 0; } }
    const u32 nl0 = s_cp_nlist, g0 = g_rsx_vp_gen, aa0 = g_rsx_aa_control;
    memcpy(v0, s_cp_val, sizeof v0); memcpy(s0, s_cp_stamp, sizeof s0); memcpy(l0, s_cp_list, sizeof l0); memcpy(&o, &s_walk_state, sizeof o); memcpy(&n, &s_walk_state, sizeof n);
    cp_rec_packet(io, w); for (u32 i = 0; i < count; i++) rsx_process_method(&o, (type == 0 ? a + i : a) << 2, gcm_read_be32_direct(p + 4u * i));
    const u32 nl1 = s_cp_nlist, g1 = g_rsx_vp_gen, aa1 = g_rsx_aa_control;
    memcpy(v1, s_cp_val, sizeof v1); memcpy(s1, s_cp_stamp, sizeof s1); memcpy(l1, s_cp_list, sizeof l1);
    memcpy(s_cp_val, v0, sizeof v0); memcpy(s_cp_stamp, s0, sizeof s0); memcpy(s_cp_list, l0, sizeof l0); s_cp_nlist = nl0; g_rsx_vp_gen = g0; g_rsx_aa_control = aa0;
    wfo_packet(&n, type, a, count, p, 0);
    const int d = memcmp(&o, &n, sizeof o) != 0 ? 1 : memcmp(v1, s_cp_val, sizeof v1) ? 2 : memcmp(s1, s_cp_stamp, sizeof s1) ? 3 : nl1 != s_cp_nlist ? 4 : memcmp(l1, s_cp_list, sizeof(u32) * nl1) ? 5 : g1 != g_rsx_vp_gen ? 6 : aa1 != g_rsx_aa_control ? 7 : 0;
    s_wfo_n[0]++;
    if (d && bad++ < 20) fprintf(stderr, "[WALK_OUT] DIFFERENCE %d: packet %08X at %08X%c", d, w, io, 10);
    s_wfo_n[2] = bad;
    memcpy(s_cp_val, v0, sizeof v0); memcpy(s_cp_stamp, s0, sizeof s0); memcpy(s_cp_list, l0, sizeof l0); s_cp_nlist = nl0; g_rsx_vp_gen = g0; g_rsx_aa_control = aa0;
    return 1;
}
void rsx_wfo_report(void) { fprintf(stderr, "[WALK_OUT] %llu packets taken; checked %llu (another %llu draw), %llu differences%c", s_wfo_n[3], s_wfo_n[0], s_wfo_n[1], s_wfo_n[2], 10); }
