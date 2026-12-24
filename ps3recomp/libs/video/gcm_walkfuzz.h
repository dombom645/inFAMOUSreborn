/* local relay "walk": WALK_FUZZ=<n> with WALK_REPLAY: every real chunk, as it is and n times damaged at random, through the old scan /
 * record / decode and the new ones (gcm_walkfast.h), with a back end that only takes notes. Compared: taken or not, words, draws, every
 * tracked register and the order they are logged in, the state and arguments of every draw, the state after the chunk -- and that the
 * flag "only offsets, constants, textures and indices changed since the last draw" is never left standing when something else did. */
typedef struct { u32 cap, n; u64* h; } FzLog;
static FzLog s_fz_l[2]; static int s_fz_side, s_fz_same; static rsx_state* s_fz_st; static rsx_state s_fz_a, s_fz_b, s_fz_ref;
static u64 s_fz_cases, s_fz_taken, s_fz_draws, s_fz_bad, s_fz_kept, s_fz_rng = 0x1234567ull;
static u32 fz_r(void) { s_fz_rng ^= s_fz_rng << 13; s_fz_rng ^= s_fz_rng >> 7; s_fz_rng ^= s_fz_rng << 17; return (u32)(s_fz_rng >> 16); }
static u64 fz_h(const void* p, size_t n) { const u8* b = (const u8*)p; u64 x = n * 0x9E3779B97F4A7C15ull; for (; n >= 8; n -= 8, b += 8) { u64 w; memcpy(&w, b, 8); x = (x ^ w) * 0xFF51AFD7ED558CCDull; x ^= x >> 32; } if (n) { u64 w = 0; memcpy(&w, b, n); x = (x ^ w) * 0xFF51AFD7ED558CCDull; x ^= x >> 32; } return x; }
static u8 s_fz_buf[2][CPV_SZ + 64];
static void fz_note(u32 prim, u32 first, u32 count)
{
    FzLog* const l = &s_fz_l[s_fz_side]; if (l->n == l->cap) { l->cap = l->cap ? l->cap * 2 : 4096; l->h = (u64*)realloc(l->h, l->cap * 8ull); }
    cpv_norm(s_fz_st, s_fz_buf[s_fz_side], prim, first, count); l->h[l->n++] = fz_h(s_fz_buf[s_fz_side], CPV_SZ);
}
static void fz_bad(const char* what, u32 tgt, u32 k, u32 a, u32 b) { if (s_fz_bad++ < 30) fprintf(stderr, "[FUZZ] %s: chunk %08X case %u, old %X new %X%c", what, tgt, k, a, b, 10); }
/* old side */
static void fz_da(void* u, u32 p, u32 f, u32 c) { (void)u; fz_note(p | 0x100u, f, c); }
static void fz_di(void* u, u32 p, u32 f, u32 c) { (void)u; fz_note(p, f, c); }
/* new side */
static int* fz_chunk(const rsx_state* st) { (void)st; s_fz_same = 0; return &s_fz_same; }
static void fz_begin(rsx_state* st, u32 touched) { (void)touched; for (u32 i = 0; i < RSX_MAX_TEXTURES; i++) st->textures[i].dirty = 0; }
static void fz_mask(rsx_state* t)
{
    memset(t->textures, 0, sizeof t->textures); memset(t->vertex_constants, 0, sizeof t->vertex_constants); for (int i = 0; i < 16; i++) t->vertex_attribs[i].offset &= 0x80000000u;
    t->vertex_constants_lo = t->vertex_constants_hi = 0; t->vertex_constants_dirty = 0; t->transform_constant_load = 0; t->index_array_offset = t->index_array_dma = 0; t->primitive_type = 0; t->in_begin_end = 0; t->begin_epoch = 0; t->imm_count = 0;
    t->surface_dirty = t->viewport_dirty = t->blend_dirty = t->depth_dirty = t->stencil_dirty = t->texture_dirty = t->vertex_dirty = t->color_mask_dirty = t->alpha_dirty = t->shader_dirty = 0;
}
static void fz_draw(rsx_state* st, u32 first, u32 count)
{
    static rsx_state t; fz_note(st->primitive_type, first, count);
    memcpy(&t, st, sizeof t); fz_mask(&t);
    if (s_fz_same) { s_fz_kept++; if (memcmp(&t, &s_fz_ref, sizeof t)) { u32 o = 0; while (((u8*)&t)[o] == ((u8*)&s_fz_ref)[o]) o++; fz_bad("flag stood but a register changed (offset in state)", 0, 0, o, 0); } }
    memcpy(&s_fz_ref, &t, sizeof t); s_fz_same = 1;
}
static void fz_end(void) {}
static void fz_report(void) { fprintf(stderr, "[FUZZ] %llu cases, %llu taken by both, %llu draws (%llu with the flag standing), %llu DIFFERENCES%c", (unsigned long long)s_fz_cases, (unsigned long long)s_fz_taken, (unsigned long long)s_fz_draws, (unsigned long long)s_fz_kept, (unsigned long long)s_fz_bad, 10); }
static void fz_case(const rsx_state* wst, u32 tgt, u32 put, u32 k)
{
    static u32 v0[CP_NIDX], v1[CP_NIDX], l1[CP_NIDX], n1; u32 nw0 = 0, nd0 = 0, nw1 = 0, nd1 = 0;
    s_fz_cases++;
    memcpy(v0, s_cp_val, sizeof v0);
    const int a = cp_scan(tgt, put, &nw0, &nd0);
    if (a < 0) { cp_record(tgt); n1 = 0; for (u32 i = 0; i < s_cp_nlist; i++) if (s_cp_list[i] < CP_NREG) l1[n1++] = s_cp_list[i]; }
    const u32 nl = s_cp_nlist; memcpy(v1, s_cp_val, sizeof v1); memcpy(s_cp_val, v0, sizeof v0); s_cp_nlist = 0; s_cp_seg++;
    const int b = wf_take(tgt, put, &nw1, &nd1);
    if ((a < 0) != (b < 0)) {
        /* allowed: more page crossings or constants than the pass has room for; an END and immediate vertices in one packet */
        if (b != CPF_LONG && a != CPF_IMM) fz_bad("taken by one only (reason)", tgt, k, (u32)a, (u32)b);
        if (b < 0) wf_undo();
        if (memcmp(s_cp_val, v0, sizeof v0)) fz_bad("tracker not restored", tgt, k, 0, 0);
        return;
    }
    if (b >= 0) { if (s_cp_nlist || memcmp(s_cp_val, v0, sizeof v0)) fz_bad("tracker not restored", tgt, k, 0, 0); return; }
    wf_consts(); s_fz_taken++;
    if (nw0 != nw1) fz_bad("words", tgt, k, nw0, nw1); if (nd0 != nd1) fz_bad("draw bound", tgt, k, nd0, nd1);
    if (nl != s_cp_nlist) fz_bad("registers logged", tgt, k, nl, s_cp_nlist);
    if (memcmp(v1, s_cp_val, sizeof v1)) { u32 i = 0; while (v1[i] == s_cp_val[i]) i++; fz_bad("register value (index)", tgt, k, i, i); }
    { u32 j = 0; for (u32 i = 0; i < s_cp_nlist; i++) if (s_cp_list[i] < CP_NREG) { if (j < n1 && l1[j] != s_cp_list[i]) { fz_bad("log order", tgt, k, l1[j], s_cp_list[i]); break; } j++; } }
    memcpy(s_cp_val, v0, sizeof v0); s_cp_nlist = 0; s_cp_seg++;
    /* decode */
    static rsx_backend nb; nb.draw_arrays = fz_da; nb.draw_indexed = fz_di;
    rsx_backend* const keep = rsx_get_backend(); const WfOps kops = g_wf_ops; const WfOps nops = { fz_chunk, fz_begin, fz_draw, fz_end, 0, 0 };
    memcpy(&s_fz_a, wst, sizeof s_fz_a); memcpy(&s_fz_b, wst, sizeof s_fz_b); s_fz_l[0].n = s_fz_l[1].n = 0;
    rsx_set_backend(&nb); g_wf_ops = nops;
    s_fz_side = 0; s_fz_st = &s_fz_a; cp_decode(&s_fz_a, tgt, 0);
    s_fz_side = 1; s_fz_st = &s_fz_b; wf_decode(&s_fz_b, tgt);
    rsx_set_backend(keep); g_wf_ops = kops;
    s_fz_draws += s_fz_l[0].n;
    if (s_fz_l[0].n != s_fz_l[1].n) fz_bad("number of draws", tgt, k, s_fz_l[0].n, s_fz_l[1].n);
    else for (u32 i = 0; i < s_fz_l[0].n; i++) if (s_fz_l[0].h[i] != s_fz_l[1].h[i]) { fz_bad("state of draw", tgt, k, i, s_fz_l[0].n); break; }
    if (s_fz_a.begin_epoch != s_fz_b.begin_epoch) fz_bad("begin count", tgt, k, s_fz_a.begin_epoch, s_fz_b.begin_epoch);
    cpv_norm(&s_fz_a, s_fz_buf[0], 0, 0, 0); cpv_norm(&s_fz_b, s_fz_buf[1], 0, 0, 0);
    if (memcmp(s_fz_buf[0], s_fz_buf[1], CPV_SZ)) { u32 o = 0; while (s_fz_buf[0][o] == s_fz_buf[1][o]) o++; if (s_fz_bad < 30) fprintf(stderr, "[FUZZ] field %s%c", cpv_field(o), 10); fz_bad("state after the chunk (offset)", tgt, k, o, 0); }
}
static void wf_fuzz(const rsx_state* wst, u32 tgt, u32 put)
{
    static int n = -1; if (n < 0) { const char* e = getenv("WALK_FUZZ"); n = e && getenv("WALK_REPLAY") ? atoi(e) : 0; if (n) fprintf(stderr, "[FUZZ] on: %d damaged copies of every chunk%c", n, 10); }
    if (!n) return;
    extern void vm_write32(uint32_t a, uint32_t v);
    cp_wait_all(); if (g_rsx_vtx_sync) g_rsx_vtx_sync();
    u32 nw = 0, nd = 0; const u32 sv = s_cp_nlist; if (sv) return;
    fz_case(wst, tgt, put, 0);
    { static u32 t; if (GetTickCount() - t > 5000u) { t = GetTickCount(); fz_report(); } }
    if (cp_scan(tgt, put, &nw, &nd) >= 0 || !nw) return;
    static const u16 hot[] = { 0x1808, 0x1824, 0x1814, 0x1818, 0x1680, 0x1A00, 0x1A10, 0x1840, 0x181C, 0x1820, 0x1EFC, 0x1F00, 0x1FC0, 0x1FF4, 0x1F7C, 0x1880, 0x1740, 0x0050, 0x0B80, 0x1D6C, 0x1D94, 0x1E9C, 0x0310, 0x1738, 0x173C, 0x0900, 0x1800, 0x1C00 };
    for (int k = 1; k <= n; k++) {
        u32 at[4], old[4]; const u32 m = 1u + fz_r() % 3u; u32 c = 0, p2 = put;
        for (u32 i = 0; i < m; i++) {
            const u32 io = tgt + 4u * (fz_r() % (nw + 1u)), ea = gcm_io2ea(io); if (!ea) continue;
            const u32 o = vm_read32(ea); u32 v; const u32 h = (fz_r() % 3u ? hot[fz_r() % (sizeof hot / 2)] + 4u * (fz_r() % 9u) : fz_r() & 0x1FFCu) & 0x1FFCu;
            switch (fz_r() % 10u) {
            case 0: v = o ^ 1u << (fz_r() & 31u); break;
            case 1: v = fz_r() ^ fz_r() << 16; break;
            case 2: case 3: case 4: v = (fz_r() % 40u) << 18 | h; break;
            case 5: case 6: v = 0x40000000u | (fz_r() % 40u) << 18 | h; break;
            case 7: v = 0x20000000u | ((tgt + 4u * (fz_r() % (nw + 1u))) & 0x1FFFFFFCu); break;
            case 8: v = fz_r() & 1u ? 0u : 0x00020000u; break;
            default: v = (fz_r() % 0x7FFu) << 18 | h; break;
            }
            at[c] = ea; old[c++] = o; vm_write32(ea, v);
        }
        if (!(fz_r() % 16u)) p2 = tgt + 4u * (fz_r() % (nw + 1u));
        fz_case(wst, tgt, p2, (u32)k);
        while (c) { c--; vm_write32(at[c], old[c]); }
    }
}

/* WALK_MIX=<percent> with WALK_REPLAY (and WALK_LIVE): that share of the recorded draws is sent as other kinds the recordings have none of
 * (no index list, quads, strips, fans, points), through the real helpers and the real back end; the words are put back afterwards. */
static u32 s_mx_at[4096], s_mx_old[4096], s_mx_n; static u64 s_mx_draws;
static int wf_mix_on(void) { static int v = -1; if (v < 0) { const char* e = getenv("WALK_MIX"); v = e && getenv("WALK_REPLAY") ? atoi(e) : 0; if (v) fprintf(stderr, "[WALK_MIX] %d %% of the draws sent as other kinds%c", v, 10); } return v; }
static void mx_put(u32 ea, u32 v) { extern void vm_write32(uint32_t a, uint32_t v); if (s_mx_n >= 4096) return; s_mx_at[s_mx_n] = ea; s_mx_old[s_mx_n++] = vm_read32(ea); vm_write32(ea, v); }
static void wf_mix(u32 tgt, u32 put)
{
    cp_wait_all(); if (g_rsx_vtx_sync) g_rsx_vtx_sync();
    int arr = 0; u32 io = tgt;
    for (u32 guard = 0; guard < 200000u && io != put; guard++) {
        const u32 ea = gcm_io2ea(io); if (!ea) return; const u32 h = vm_read32(ea);
        if (h & 0xA0030003u) return;                                 /* jump, call, return */
        const u32 n = h >> 18 & 0x7FFu, m = h & 0x1FFCu;
        if (m == 0x1808u && n == 1u) { const u32 va = gcm_io2ea(io + 4u); if (!va) return;
            if (vm_read32(va) == 5u) { arr = 0; if ((int)(fz_r() % 100u) < wf_mix_on()) { static const u8 k[] = { 5, 5, 8, 8, 6, 7, 1 }; const u32 pr = k[fz_r() % 7u]; s_mx_draws++;
                if (pr != 5u) mx_put(va, pr); arr = pr == 5u || (fz_r() & 1u); } } }
        else if (m == 0x1824u && arr) mx_put(ea, (h & ~0x1FFCu) | 0x1814u);
        io += 4u + n * 4u;
    }
}
static void wf_mix_back(void)
{
    extern void vm_write32(uint32_t a, uint32_t v);
    cp_wait_all(); if (g_rsx_vtx_sync) g_rsx_vtx_sync();
    while (s_mx_n) { s_mx_n--; vm_write32(s_mx_at[s_mx_n], s_mx_old[s_mx_n]); }
    static u32 t; if (GetTickCount() - t > 4000u) { t = GetTickCount(); fprintf(stderr, "[WALK_MIX] %llu draws changed%c", (unsigned long long)s_mx_draws, 10); }
}
