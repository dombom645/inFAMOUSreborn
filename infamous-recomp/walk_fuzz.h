/* Included by ppu_replay.cpp only. PPU_REPLAY_WALK=<frames>: the frame's scene step func_0024B2B0 on every image, by the original code up to the scene walk
 * func_000B1730, so that the lists of what is drawn are filled; from there the walk, old and new, all memory compared.
 * PPU_REPLAY_WALK_CNT=<hex>,..: how often these functions run in one walk. */
void func_0024B2B0(ppu_context*); void func_000B1730(ppu_context*); void func_00332540(ppu_context*);
void wk_census();   /* main_walk.h */
static uint8_t* w_at[64]; static uint8_t w_byte[64]; static unsigned w_n[64]; static uint32_t w_fn[64]; static int w_cnt, w_step = -1; static uint8_t* w_stop; static uint8_t w_stopb; alignas(16) static ppu_context w_ctx; static bool w_hit;
static void w_put(uint8_t* p, uint8_t v) { DWORD o; VirtualProtect(p, 1, PAGE_EXECUTE_READWRITE, &o); *(volatile uint8_t*)p = v; FlushInstructionCache(GetCurrentProcess(), p, 1); VirtualProtect(p, 1, o, &o); }
static LONG CALLBACK w_veh(EXCEPTION_POINTERS* ep)
{
    const DWORD code = ep->ExceptionRecord->ExceptionCode; uint8_t* a = (uint8_t*)ep->ExceptionRecord->ExceptionAddress;
    if (code == EXCEPTION_SINGLE_STEP && w_step >= 0) { w_put(w_at[w_step], 0xCC); w_step = -1; ep->ContextRecord->EFlags &= ~0x100u; return EXCEPTION_CONTINUE_EXECUTION; }
    if (code != EXCEPTION_BREAKPOINT) return EXCEPTION_CONTINUE_SEARCH;
    if (a == w_stop) { w_put(a, w_stopb); w_stop = nullptr; w_ctx = *(const ppu_context*)ep->ContextRecord->Rcx; w_hit = true; return EXCEPTION_CONTINUE_SEARCH; }   /* ends the call (safe_call) */
    for (int i = 0; i < w_cnt; i++) if (a == w_at[i]) { w_n[i]++; w_put(a, w_byte[i]); w_step = i; ep->ContextRecord->EFlags |= 0x100u; return EXCEPTION_CONTINUE_EXECUTION; }
    return EXCEPTION_CONTINUE_SEARCH;
}
static uint8_t* w_body(Fn f) { uint8_t* p = (uint8_t*)f; while (*p == 0xE9) p += 5 + *(int32_t*)(p + 1); return p; }
/* PPU_REPLAY_WALK_FUZZ=<n>: invented inputs for the parts that can stand alone, in fresh memory */
static void walk_fuzz(const ppu_context& c0, int k, int N)
{
    static uint32_t M; const uint32_t SZ = 1u << 19; DWORD old;
    if (!M) { for (uint32_t a = 0xD0000000u; a >= 0x40000000u && !M; a -= 0x01000000u) { bool fr = true; for (uint32_t p = a >> 12; p < (a + SZ) >> 12; p++) fr = fr && !s_state[p]; if (fr) M = a; } if (!M || !VirtualAlloc(vm_base + M, SZ, MEM_COMMIT, PAGE_READWRITE)) { fprintf(stderr, "[WFUZZ] no memory\n"); return; } }
    uint64_t sd = 0xA0761D6478BD642Full * (k + 1) + (getenv("PPU_REPLAY_SEED") ? strtoull(getenv("PPU_REPLAY_SEED"), 0, 0) * 7919 : 0); auto rng = [&]() { uint64_t z = (sd += 0x9E3779B97F4A7C15ull); z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return (uint32_t)((z ^ (z >> 31)) >> 7); };
    auto W = [&](uint32_t o, uint32_t v) { v = _byteswap_ulong(v); memcpy(vm_base + M + o, &v, 4); }; auto H = [&](uint32_t o, uint32_t v) { const uint16_t x = _byteswap_ushort((uint16_t)v); memcpy(vm_base + M + o, &x, 2); };
    auto F = [&](uint32_t o, float f) { uint32_t u; memcpy(&u, &f, 4); W(o, u); }; auto fl = [&](float r) { return ((int)(rng() % 20001) - 10000) * r * 0.0001f; }; static unsigned op[16], ret[2]; const int rep = s_rep; s_rep = 1;
    static const uint32_t fn[] = { 0x44A5A8, 0x447DAC, 0x253028, 0x337030, 0x299AF8, 0x29B460, 0x169F90 }; const uint32_t W_PASS = 0x7CD084;
    for (int t = 0; t < N; t++) {
        const uint32_t f = fn[t % 7]; const NatEntry* e = nat_find(f); s_tick++; s_idx = t; s_what = "invented"; VirtualProtect(vm_base + M, SZ, PAGE_READWRITE, &old); memset(vm_base + M, 0, 0x8000); alignas(16) ppu_context c = c0; c.gpr[1] -= 0x800;
        if (f == 0x44A5A8) {
            const uint32_t n = rng() % (rng() % 3 ? 60 : 1500), v = 1 + rng() % (rng() % 2 ? 4 : 5000), sorted = rng() % 4; for (uint32_t i = 0; i < 300; i++) { const uint32_t m = 0x10000 + i * 0x400; W(m + 0x324, rng() % 5 - 1); W(m + 0x328, rng() % 3 ? 0 : rng() % 4 - 1); W(m + 0x32C, rng() % 9 ? rng() % v : rng() << 9); }
            for (uint32_t i = 0; i < n; i++) { W(0x1000 + i * 4, M + 0x60000 + i * 16); W(0x60000 + i * 16, M + 0x10000 + (sorted == 0 ? 0 : sorted == 1 ? i * 300 / n : rng() % 300) * 0x400); W(0x60004 + i * 16, sorted == 0 ? i / 7 : rng() % v % 6); } W(0x100, 0xB0608); W(0x104, (uint32_t)c0.gpr[2]);
            c.gpr[3] = M + 0x1000; c.gpr[4] = n; c.gpr[5] = 4; c.gpr[6] = M + 0x100;
        } else if (f == 0x447DAC) { for (uint32_t o = 0x1000; o < 0x4000; o += 4) W(o, rng() << 8 ^ rng()); c.gpr[3] = M + 0x1000 + rng() % 0x1000; c.gpr[4] = M + 0x1000 + rng() % 0x1000; c.gpr[5] = rng() % (rng() % 2 ? 40 : 0x1800);
        } else if (f == 0x253028) {
            const uint32_t L = 0x1000, B = 0x1100, O = 0x1200; for (uint32_t i = 0; i < 40; i++) { const uint32_t o = 0x2000 + i * 0x200; vm_base[M + o + 0x58] = rng() % 6 == 0; W(o + 0x1C, i && rng() % 3 == 0 ? M + 0x2000 + (rng() % i) * 0x200 : 0); for (int j = 0; j < 4; j++) F(o + 0x1C0 + j * 4, R32(0x9060E0 + 0x130) ? fl(1) : fl(1)); F(o + 0x1C8, rng() % 4 ? 1e9f : fl(100)); }
            /* lists of commands: list i may call lists after it */
            const int nl = 24; for (int i = nl - 1; i >= 0; i--) {
                const uint32_t b = 0x10000 + i * 0x800; uint32_t o = b; auto sub = [&](uint32_t at, uint32_t ln, bool w) { const int j = i + 1 + (int)(rng() % 6); const uint32_t n = j < nl && rng() % 5 < 2 ? R32(M + 0x9000 + j * 4) : 0; W(at, M + 0x10000 + (j < nl ? j : 0) * 0x800); w ? W(ln, n) : H(ln, n); };
                auto box = [&](uint32_t a) { vm_base[M + a] = rng() % 12 ? rng() % 5 : 32; for (int j = 1; j < 4; j++) vm_base[M + a + j] = (uint8_t)rng(); vm_base[M + a + 4] = rng() % 12 ? rng() % 6 : 32; for (int j = 5; j < 8; j++) vm_base[M + a + j] = (uint8_t)rng(); };
                for (int n = rng() % 7; n > 0; n--) { uint32_t p = (i > nl - 6 && rng() % 2) ? 9 : rng() % 15; if (p == 7 || p == 8) p = 9; op[p]++; memset(vm_base + M + o, 0, 0x50); vm_base[M + o] = (uint8_t)p; uint32_t z = 0;
                    if (p == 0) { H(o + 2, 4); z = 4; } else if (p == 1) { box(o + 4); H(o + 2, 0); z = 12; } else if (p == 2) { box(o + 4); sub(o + 12, o + 2, false); z = 16; } else if (p == 3) z = 12; else if (p == 4) { sub(o + 12, o + 8, false); z = 16; } else if (p == 5 || p == 6) { sub(o + 12, o + 8, false); z = 24; }
                    else if (p == 10) { sub(o + 4, o + 2, false); z = 24; } else if (p == 11) { sub(o + 4, o + 8, true); for (int j = 0; j < 12; j++) F(o + 0x18 + j * 4, j < 9 ? (rng() % 2 ? fl(1) : (float)(j % 4 == 0)) : fl(80)); z = 0x48; } else if (p == 12) { sub(o + 4, o + 2, false); z = 20; } else if (p > 12) { sub(o + 4, o + 2, false); z = 28; }
                    else if (p == 9) { W(o + 4, M + 0x2000 + rng() % 40 * 0x200); z = 8; } if (p == 1) { /* jumps over the next one */ W(o + 12, 0x09000000); W(o + 16, M + 0x2000 + rng() % 40 * 0x200); H(o + 2, 8); z += 8; } o += z; }
                W(0x9000 + i * 4, o - b); }
            for (uint32_t i = 0; i < 3; i++) { const uint32_t n = 0x1300 + i * 0x100; if (i == 0) W(L, M + n); else W(n - 0x100 + 0x98, M + n); if (rng() % 5) { W(n + 0x70, M + 0x1600 + i * 0x40); const int j = rng() % 3; W(0x1620 + i * 0x40, R32(M + 0x9000 + j * 4)); W(0x1624 + i * 0x40, M + 0x10000 + j * 0x800); } }
            const float r = rng() % 3 ? 400.0f : 60.0f; for (int j = 0; j < 3; j++) { const float a = fl(300); F(B + j * 4, a - r); F(B + 16 + j * 4, a + r); } W(O, M + 0x40000); W(O + 4, rng() % 5); W(O + 12, 0xF000); c.gpr[3] = M + L; c.gpr[4] = M + B; c.gpr[5] = M + O;
        } else if (f == 0x337030) {
            const uint32_t n = 1 + rng() % 200; for (uint32_t i = 0; i < n; i++) { const uint32_t o = 0x2000 + i * 0x20; const int ax = rng() % 4; for (int j = 0; j < 3; j++) F(o + j * 4, ax == 3 ? fl(1) : (float)(j == ax)); F(o + 12, fl(100)); for (int j = 0; j < 2; j++) W(o + 16 + j * 4, 2 * i + 1 + j < n && rng() % 5 ? M + 0x2000 + (2 * i + 1 + j) * 0x20 : 0); }
            W(0x1004, M + 0x2000); for (int j = 0; j < 4; j++) { const float a = fl(100), r = fl(30); F(0x1010 + j * 4, a - fabsf(r)); F(0x1020 + j * 4, a + fabsf(r)); } c.gpr[3] = M + 0x1000; c.gpr[4] = M + 0x1010;
        } else {
            /* a command buffer (sometimes nearly full: refused, or written over the end), a pass with patches into its program, a material */
            const uint32_t G = 0x1000, A = 0x1100; const uint32_t room = rng() % 5 ? 0x8000 : rng() % 0x100; W(G, M + 0x20000); W(G + 8, M + 0x20000 + (rng() % 64) * 4); W(G + 4, R32(M + G + 8) + (room & ~3u)); W(G + 12, rng() % 2 ? M + 0x1080 : 0); W(0x1080, 0x4CC430); W(0x1084, (uint32_t)c0.gpr[2]);
            const uint32_t T = 0x3000; vm_base[M + 0x1200 + 0x28] = 1; W(0x1200 + 0x1C, M + T); W(0x1200 + 0x24, M + 0x30000); for (uint32_t i = 0; i < 0x40; i++) { const uint32_t x = 0x200 + i * 16, m = rng() % 4; W(T + 0x18 + i * 4, x); H(T + x, m); for (uint32_t j = 0; j < m; j++) H(T + x + 2 + j * 2, rng() % 0x100); }
            for (uint32_t o = 0x5000; o < 0x7000; o += 4) rng() % 3 ? F(o, fl(4)) : W(o, rng() % 40); for (uint32_t o = 0x7000; o < 0x7800; o += 4) memcpy(vm_base + M + o, vm_base + M + o - 0x2000, 4); for (int i = 0; i < 60; i++) W(0x7000 + (rng() % 0x200) * 4, rng());
            const uint32_t D = 0x1800;
            if (f == 0x299AF8) { const uint32_t n = rng() % 18; W(D + 0x138, n); W(D + 0x150, rng() % 4); for (uint32_t i = 0; i < n; i++) { W(D + 0x54 + i * 12, rng() % 13); W(D + 0x58 + i * 12, rng() % 0x38); W(D + 0x5C + i * 12, rng() % 0x80); } W(0x1700, M + 0x1200); { const uint32_t v = _byteswap_ulong(rng() % 6 ? M + 0x1700 : 0); memcpy(vm_base + W_PASS, &v, 4); }
                c.gpr[3] = M + D; c.gpr[4] = M + 0x5000; c.gpr[5] = rng() % 4 ? M + 0x7000 : 0; c.gpr[6] = M + G; }
            else if (f == 0x29B460) { const uint32_t n = rng() % 9; W(D + 0x168, n); W(D + 0x15C, rng() % 3); W(D + 0x160, rng() % 5); uint32_t o = 0x5000 + R32(M + D + 0x15C) * 0x2C + 4 + R32(M + D + 0x160) * 4; static const uint8_t kd[] = { 7, 8, 7, 8, 4, 10 }; for (uint32_t s = 0x140; s < 0x15C; s += 4) W(D + s, rng() % 7 ? rng() % 16 : ~0u);
                for (uint32_t i = 0; i < n; i++) { const uint32_t q = kd[rng() % 6]; W(D + 0x16C + i * 4, q); if (q == 7) { F(o, fl(10)); F(o + 4, fl(30)); F(o + 8, (float)(rng() % 9)); F(o + 12, (float)(rng() % 9)); o += 16; } else { W(o, rng() % 4); o += 4; } }
                F(A + 0x120, fl(3)); W(A + 0x124, rng() << 9); F(A + 0x128, fl(1.2f)); for (int i = 0; i < 0x20; i++) W(A + 0x1DC + i * 4, rng()); static const uint8_t b4[] = { 0, 1, 2, 4, 8 };
                c.gpr[3] = M + D; c.gpr[4] = M + 0x5000; c.gpr[5] = rng() % 256; c.gpr[6] = b4[rng() % 5]; c.gpr[7] = M + 0x6000; c.gpr[8] = M + A; c.gpr[9] = 0; c.gpr[10] = M + G; }
            else {   /* haze: camera, object (its kind = its second word), the two settings and the time between them */
                const uint32_t cam = 0x2000, ob = 0x8000; memset(vm_base + M + ob, 0, 0xC00); const float r = rng() % 2 ? 4 : 300; for (int j = 0; j < 4; j++) { F(cam + 0x9B0 + j * 4, fl(r)); F(ob + 0x90 + j * 4, fl(r)); F(0x8E80 + j * 4, fl(1)); F(ob + 0xAE0 + j * 4, fl(1)); F(ob + 0xAF0 + j * 4, fl(1)); F(ob + 0xB00 + j * 4, fl(1)); F(ob + 0xB10 + j * 4, fl(1)); }
                if (rng() % 9 == 0) memcpy(vm_base + M + cam + 0x9B0, vm_base + M + ob + 0x90, 16); W(ob, M + 0x8F00); W(0x8F08, M + 0x1080); W(ob + 4, rng() % 15); W(ob + 0x14, M + 0x8E00); vm_base[M + ob + 0x64] = rng() % 2; vm_base[M + ob + 0xADC] = rng() % 2; W(ob + 0x60, rng() % 5 - 1); W(ob + 0x1C, rng() % 2 ? M + 0x9000 : 0); W(0x90F8, M + 0x9200);
                for (int i = 0; i < 6; i++) for (int j = 0; j < 16; j++) F(0x9200 + i * 64 + j * 4, j < 12 ? fl(1) : fl(40)); const float w = rng() % 4 ? (rng() % 2 ? 50.0f : 1e-5f) : 0.0f; for (int s = 0; s < 2; s++) { const uint32_t o = 0xA000 + s * 0x400; for (int j = 0; j < 16; j++) F(o + 0x1A0 + j * 4, fl(1)); const float a = fl(60); F(o + 0x1A0, a); F(o + 0x1A4, a + w * (s ? 1 : 0.7f)); }
                { const uint32_t v[3] = { _byteswap_ulong(M + 0xA000), _byteswap_ulong(M + 0xA400), 0 }; memcpy(vm_base + 0x922C80, v, 8); uint32_t u; const float q = (float)(rng() % 101) * 0.01f; memcpy(&u, &q, 4); u = _byteswap_ulong(u); memcpy(vm_base + 0x922C88, &u, 4); }
                c.gpr[3] = M + cam; c.gpr[4] = M + ob; c.gpr[5] = M + 0x7F00; c.gpr[6] = M + 0x7F10; }
        }
        VirtualProtect(vm_base + M, SZ, PAGE_READONLY, &old); for (uint32_t p = M >> 12; p < (M + SZ) >> 12; p++) s_state[p] = 1;
        static const NatEntry* E; E = e; struct G { static void o(ppu_context* c) { s_deep = 1; E->orig(c); drain_r(c); s_deep = 0; if (E->addr == 0x253028) ret[1] += R32((uint32_t)c->gpr[21] + 4); } static void n(ppu_context* c) { s_deep = 2; E->neu(c); drain_r(c); s_deep = 0; } };
        compare(f, G::o, G::n, e->ret, &c); finish();
    }
    s_rep = rep; fprintf(stderr, "[WFUZZ] m%d: %d invented; list commands used:", k, N); for (int i = 0; i < 16; i++) if (op[i]) fprintf(stderr, " %d:%u", i, op[i]); fprintf(stderr, "\n");
}
static void walk_test(const ppu_context& c0, int k)
{
    if (const char* e = getenv("PPU_REPLAY_WALK_FUZZ")) { walk_fuzz(c0, k, atoi(e)); return; }
    static bool on; if (!on) { on = true; AddVectoredExceptionHandler(1, w_veh); }
    const int frames = atoi(getenv("PPU_REPLAY_WALK")); const uint32_t toc = (uint32_t)c0.gpr[2], obj = R32(R32(toc - 0x7D48) - 0x7FF8); alignas(16) static ppu_context c;
    for (int t = 0; t < frames; t++) {
        c = c0; c.gpr[1] -= 0x800; c.gpr[3] = obj; c.lr = 0x192D80; w_hit = false; w_stop = w_body(func_000B1730); w_stopb = *w_stop; w_put(w_stop, 0xCC);
        s_deep = 1; s_cur = 0x24B2B0; s_what = "scene step"; const bool ok = safe_call(func_0024B2B0, &c); s_deep = 0;
        if (!w_hit) { if (w_stop) w_put(w_stop, w_stopb); fprintf(stderr, "[WALK] m%d frame %d: the walk was not reached (%s, code %X rip %llX addr %llX)\n", k, t, ok ? "returned" : "crash", ok ? 0 : s_xcode, ok ? 0ull : (unsigned long long)s_xrip, ok ? 0ull : (unsigned long long)s_xaddr); break; }
        const uint32_t q = (uint32_t)w_ctx.gpr[3]; fprintf(stderr, "[WALK] m%d frame %d: list %08X, %u objects\n", k, t, q, R32(q + 8));
        if (const char* e = getenv("PPU_REPLAY_WALK_CNT")) {
            w_cnt = 0; for (char* z; *e && w_cnt < 64; e = *z == ',' ? z + 1 : z) { const uint32_t v = strtoul(e, &z, 16); if (z == e) break; Fn f = find_fn(v); if (!f) continue; w_fn[w_cnt] = v; w_at[w_cnt] = w_body(f); w_byte[w_cnt] = *w_at[w_cnt]; w_n[w_cnt++] = 0; }
            cur_to(&Page::start); for (int i = 0; i < w_cnt; i++) w_put(w_at[i], 0xCC); c = w_ctx; s_deep = 1; const bool g = safe_call(func_000B1730, &c); s_deep = 0; for (int i = 0; i < w_cnt; i++) w_put(w_at[i], w_byte[i]);
            fprintf(stderr, "[WALK] calls%s:", g ? "" : " (crash)"); for (int i = 0; i < w_cnt; i++) fprintf(stderr, " %06X:%u", w_fn[i], w_n[i]); fprintf(stderr, "\n"); w_cnt = 0; to_cur(&Page::start);
        }
        /* the command buffer first: where the two part */
        static std::vector<uint8_t> w_was; static uint32_t w_from, w_left; w_from = R32(0x8E40D4 + 8); w_left = 0x80000;
        struct G { static void o(ppu_context* c) { s_deep = 1; func_000B1730(c); drain_r(c); s_deep = 0; w_was.assign(vm_base + w_from, vm_base + w_from + w_left); }
            static void n(ppu_context* c) {
                s_deep = 2; func_000B1730(c); drain_r(c); s_deep = 0; if (w_was.empty()) return;
                for (uint32_t i = 0; i < w_left; i += 4) if (memcmp(&w_was[i], vm_base + w_from + i, 4)) {
                    fprintf(stderr, "[WALK] buffer parts at +%X of +%X:", i, R32(0x8E40D4 + 8) - w_from); for (int k = 0; k < 2; k++) { fprintf(stderr, k ? " | new" : " old"); for (uint32_t j = i > 40 ? i - 40 : 0; j < i + 48; j += 4) { uint32_t v; memcpy(&v, k ? vm_base + w_from + j : &w_was[j], 4); fprintf(stderr, "%s%X", j == i ? " >" : " ", _byteswap_ulong(v)); } }
                    fprintf(stderr, "\n"); break; }
                w_was.clear(); } };
        if (const char* e = getenv("PPU_REPLAY_WALK_PROF")) {   /* where the new walk's time goes: the place of the main thread every ~50 us, over that many walks */
            static volatile bool in, stop; stop = in = false; static std::vector<uint32_t> hit; hit.assign((((IMAGE_NT_HEADERS*)((uint8_t*)GetModuleHandle(0) + ((IMAGE_DOS_HEADER*)GetModuleHandle(0))->e_lfanew))->OptionalHeader.SizeOfImage >> 4) + 1, 0);
            HANDLE me; DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &me, 0, FALSE, DUPLICATE_SAME_ACCESS);
            HANDLE th = CreateThread(0, 0, [](void* h) -> DWORD { const uint64_t base = (uint64_t)GetModuleHandle(0); while (!stop) { LARGE_INTEGER a, b; QueryPerformanceCounter(&a); do { _mm_pause(); QueryPerformanceCounter(&b); } while (b.QuadPart - a.QuadPart < 500);
                if (!in) continue; SuspendThread((HANDLE)h); CONTEXT x; x.ContextFlags = CONTEXT_CONTROL; GetThreadContext((HANDLE)h, &x); if (in) { const uint64_t r = (x.Rip - base) >> 4; hit[r < hit.size() ? r : hit.size() - 1]++; } ResumeThread((HANDLE)h); } return 0; }, me, 0, 0);
            cur_to(&Page::start); const int n = atoi(e); for (int i = 0; i < n; i++) { to_cur(&Page::start); c = w_ctx; s_deep = 2; in = true; safe_call(func_000B1730, &c); drain_r(&c); in = false; s_deep = 0; } stop = true; WaitForSingleObject(th, 1000); to_cur(&Page::start);
            for (size_t i = 0; i < hit.size(); i++) if (hit[i]) fprintf(stderr, "[WP] %zX %u\n", i << 4, hit[i]);
        }
        if (const char* e = getenv("PPU_REPLAY_WALK_TIGHT")) {   /* the whole walk again with a command buffer that is full after a while and gets no more room */
            static uint32_t len; cur_to(&Page::start); G::o(&(c = w_ctx)); len = R32(0x8E40DC) - w_from; w_was.clear(); to_cur(&Page::start); const int n = atoi(e); fprintf(stderr, "[WALK] %d walks with less room than %X\n", n, len);
            for (int i = 0; i < n; i++) { const uint32_t v = _byteswap_ulong(w_from + (uint32_t)((uint64_t)(len + 64) * (uint32_t)(i * 2654435761u + 12345u) >> 32 & ~3u)), z = 0; memcpy(vm_base + 0x8E40D8, &v, 4); memcpy(vm_base + 0x8E40E0, &z, 4); s_idx = 100 + i; s_what = "tight walk"; c = w_ctx; compare(0xB1730, G::o, G::n, 0, &c); }
        }
        s_idx = t; s_what = "walk"; c = w_ctx; compare(0xB1730, G::o, G::n, 0, &c);
    }
    wk_census(); finish();
}
