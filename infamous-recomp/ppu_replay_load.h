/* local: offline tests of the loading steps (included by ppu_replay.cpp, 2026-12-21).
 * PPU_REPLAY_TREE=<n>: 002520E0 (search trees over a zone's objects) for every zone of the image, first as it is, then <n> times with
 * its objects shuffled and some left out: original tree builder against the new one, whole rebuild, all memory compared. */
void tree_fuzz(int N, uint64_t sd, char* out, size_t len); extern unsigned g_tree_n[5]; extern uint64_t g_tree_t[6]; void func_002520E0(ppu_context*); void func_00217760(ppu_context*);
struct Rng { uint64_t sd; uint64_t operator()() { uint64_t z = (sd += 0x9E3779B97F4A7C15ull); z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return z ^ (z >> 31); } };
static void tree_test(const ppu_context& c0, int k)
{
    const uint32_t g = R32((uint32_t)c0.gpr[2] - 0x7EC4), mgr = R32(g - 0x7F98); std::vector<uint32_t> Z; for (uint32_t z = R32(mgr); z && Z.size() < 200; z = R32(z + 0x98)) Z.push_back(z);
    Rng rng{ 0x9E3779B97F4A7C15ull * (k + 1) };
    struct G { static void o(ppu_context* c) { s_deep = 1; func_002520E0(c); drain_r(c); s_deep = 0; } static void n(ppu_context* c) { s_deep = 2; func_002520E0(c); drain_r(c); s_deep = 0; } };
    const int N = atoi(getenv("PPU_REPLAY_TREE")); unsigned objs = 0; for (uint32_t z : Z) objs += R32(z + 0x78); fprintf(stderr, "[TREE] m%d: %zu zones, %u objects\n", k, Z.size(), objs);
    for (int r = 0; r <= N; r++) for (size_t i = 0; i < Z.size(); i++) {
        const uint32_t z = Z[i], d = R32(z + 0x74); const uint32_t n = R32(z + 0x78); if (!n || (r && n < 2)) continue;
        s_idx = (int)(r * 1000 + i); s_what = r ? "shuffled" : "as it is"; cur_to(&Page::start);
        if (r) { for (uint32_t a = n - 1; a; a--) { const uint32_t b = (uint32_t)(rng() % (a + 1)), x = R32(d + a * 4), y = R32(d + b * 4); vm_write32(d + a * 4, y); vm_write32(d + b * 4, x); } if (rng() % 3) vm_write32(z + 0x78, 1 + (uint32_t)(rng() % n)); }
        vm_base[z + 0x94] = 1; alignas(16) static ppu_context c; c = c0; c.gpr[1] = c0.gpr[1] - 0x800; c.gpr[3] = z; c.lr = 0x10; if (getenv("TREE_INNER")) { s_deep = 0; safe_call(func_002520E0, &c); } else compare(0x2520E0, G::o, G::n, 0, &c); finish(); }
    fprintf(stderr, "[TREE] m%d: new builder %u calls, %u handed back, %u nodes made, %u sorted by the original, %u with equal pairs\n", k, g_tree_n[0], g_tree_n[1], g_tree_n[2], g_tree_n[3], g_tree_n[4]);
    if (const char* e = getenv("TREE_FUZZ")) { char b[300]; tree_fuzz(atoi(e), 77 + (uint64_t)c0.gpr[1] * (k + 1), b, sizeof b); fprintf(stderr, "[TREE] %s\n", b); }
    const double n = g_tree_n[0] ? g_tree_n[0] : 1; fprintf(stderr, "[TREE] cycles per call: sort %.0f, build %.0f (of it: node memory %.0f, queue memory %.0f), end %.0f\n", g_tree_t[0] / n, g_tree_t[1] / n, g_tree_t[3] / n, g_tree_t[4] / n, g_tree_t[2] / n);
}
/* PPU_REPLAY_FIND=<n>: object searches (zone_load.cpp, ZONE_CHECK compares each with the original) while objects change places in their lists */
void zone_find_stats(char* b, size_t n);
static void find_test(const ppu_context& c0, int k)
{
    s_track = false; DWORD old; for (uint64_t p = 0; p < 1u << 20; p++) if (s_state[p]) VirtualProtect(vm_base + (p << 12), 4096, PAGE_READWRITE, &old);
    const uint32_t B = R32(R32((uint32_t)c0.gpr[2] - 0x7C98) - 0x7FD8); std::vector<uint32_t> H, O, W;
    for (uint32_t cl = 2; cl <= 0xC5; cl++) { const uint32_t h = B + cl * 8 + 0x10000 - 24468; if (R32(h)) H.push_back(h); for (uint32_t o = R32(h); o; o = R32(o + 0x38)) O.push_back(o); }
    for (uint32_t o : O) for (uint32_t x = R32(o + 0x18); x; x = R32(x + 0x18)) { const uint32_t q = R32(x + 0x14), w = q ? R32(q + 4) : 0; if (w && vm_base[w + 0xAB] == 2) W.push_back(x); }
    fprintf(stderr, "[FIND] m%d: %zu objects in %zu lists, %zu owners\n", k, O.size(), H.size(), W.size()); if (W.empty()) return;
    Rng rng{ 0xD1B54A32D192ED03ull * (k + 1) };
    uint32_t M = 0; for (uint32_t a = 0xF0000000u; a >= 0x40000000u && !M; a -= 0x01000000u) { bool fr = true; for (uint32_t p = 0; p < 256; p++) fr = fr && !s_state[(a >> 12) + p]; if (fr) M = a; } if (!M || !VirtualAlloc(vm_base + M, 1u << 20, MEM_COMMIT, PAGE_READWRITE)) return;
    std::vector<uint32_t> out; const int N = atoi(getenv("PPU_REPLAY_FIND"));
    for (int r = 0; r < N; r++) {
        const unsigned moves = r % 4 == 0 ? 0 : r % 4 == 1 ? 1 : (unsigned)(rng() % 300);
        for (unsigned j = 0; j < moves; j++) {   /* taken out, or put back somewhere */
            if (!out.empty() && rng() % 2) { const uint32_t x = out.back(); out.pop_back(); const uint32_t h = H[rng() % H.size()]; if (rng() % 2 && R32(h)) { const uint32_t f = R32(h); vm_write32(x + 0x38, R32(f + 0x38)); vm_write32(f + 0x38, x); } else { vm_write32(x + 0x38, R32(h)); vm_write32(h, x); } }
            else { uint32_t at = H[rng() % H.size()]; uint32_t x = R32(at); for (unsigned s = (unsigned)(rng() % 400); x && s; s--) { const uint32_t nx = R32(x + 0x38); if (!nx) break; at = x + 0x38; x = nx; } if (x) { vm_write32(at, R32(x + 0x38)); out.push_back(x); } } }
        vm_write32(M, M + 0x1000); vm_write32(M + 4, 0); vm_write32(M + 8, 0); vm_write32(M + 12, 0x20000);
        alignas(16) ppu_context c = c0; c.gpr[1] = c0.gpr[1] - 0x800; c.gpr[3] = W[rng() % W.size()]; c.gpr[4] = M; c.lr = 0x10; if (!safe_call(func_00217760, &c)) { fprintf(stderr, "[FIND] crash in round %d\n", r); return; }
    }
    char b[300]; zone_find_stats(b, sizeof b); fprintf(stderr, "[FIND] m%d: %s\n", k, b);
}
