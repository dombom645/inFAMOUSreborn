/* Included by ppu_replay.cpp only. PPU_REPLAY_CHR=<rounds>: the characters of an image: first as recorded, then <rounds> times each with changed clips. main_char.h against the originals. */
static uint64_t s_cs; static uint32_t crng() { uint64_t z = (s_cs += 0x9E3779B97F4A7C15ull); z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return (uint32_t)((z ^ (z >> 31)) >> 7); }
static void CW(uint32_t a, uint32_t v) { v = _byteswap_ulong(v); memcpy(vm_base + a, &v, 4); } static void CF(uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); CW(a, u); } static float CR(uint32_t a) { const uint32_t u = R32(a); float f; memcpy(&f, &u, 4); return f; }
static unsigned s_cst[16];
struct ChIt { uint32_t obj, item, fn, toc; };
static std::vector<ChIt> ch_items(const ppu_context& c0)
{
    std::vector<ChIt> I; for (int l = 0; l < 2; l++) { const uint32_t q = (uint32_t)c0.gpr[3] + l * 20 + 0x10000 - 17544, arr = R32(q + 4), n = R32(q + 8); if (n > 4000) continue;
        for (uint32_t i = 0; i < n; i++) { const uint32_t o = R32(arr + i * 4), d = R32(R32(o) + 8); I.push_back({ o - 0xA0, o, R32(d), R32(d + 4) }); } }
    return I;
}
static void ch_cmp(uint32_t fn, ppu_context c) { const NatEntry* e = nat_find(fn); static const NatEntry* E; E = e; struct G { static void o(ppu_context* c) { s_deep = 1; E->orig(c); drain_r(c); s_deep = 0; } static void n(ppu_context* c) { s_deep = 2; E->neu(c); drain_r(c); s_deep = 0; } }; compare(fn, G::o, G::n, e->ret, &c); }
/* the animation blend: clips of the list changed in place */
static void ch_mess(uint32_t M, int32_t now, const std::vector<uint32_t>& evs)
{
    static const uint8_t kd[] = { 0, 1, 2, 4, 8, 0, 4, 3 }; const uint32_t r = crng();
    if (r % 3 == 0) CW(M + 0x698, crng() ^ crng() << 9); if (!evs.empty() && crng() % 2) { const uint32_t e = evs[crng() % evs.size()]; CW(M + 0x674, R32(e)); CW(M + 0x678, R32(e + 4)); }
    int n = 0; for (uint32_t s = R32(M + 0x618); s && n < 16; s = R32(s + 8), n++) {
        const uint32_t inst = R32(s + 4), clip = R32(inst + 0x14); if (crng() % 3 == 0) continue; const float len = CR(s + 0x2C); auto f1 = []() { return (float)(int)(crng() % 1001) * 0.001f; };
        CF(s + 0x28, crng() % 8 ? len * f1() : len * (f1() * 3 - 1)); if (crng() % 2) { const int32_t a = now - (int32_t)(crng() % 90000), b = a + (int32_t)(crng() % 120000); CW(s + 0x18, a); CW(s + 0x1C, b); }
        const uint32_t w = crng() % 9; CF(s + 0x20, w == 0 ? 0 : w < 4 ? 1 : f1()); CF(s + 0x24, w == 1 ? 0 : w == 5 || w == 2 ? 1 : w == 6 ? 5e-5f : f1()); if (crng() % 3 == 0) vm_base[s + 0x10] ^= (crng() & 3) << 6; if (crng() % 9 == 0) if (const uint32_t p = R32(s + 8)) CW(s + 0x14, R32(p + 0x14));
        if (crng() % 11 == 0) if (const uint32_t p = R32(s + 8)) CW(s + 4, R32(p + 4)); if (crng() % 4 == 0) vm_base[clip + 0x69] = kd[crng() % 8]; if (crng() % 4 == 0) CF(clip + 0x6C, f1());
        const uint32_t cnt = R32(clip + 0x44), tab = R32(R32(inst + 0x1C) + 0x98); s_cst[cnt == 0 ? 0 : cnt == 1 ? 1 : R32(clip + 0x4C) ? 3 : 2]++; s_cst[4 + (vm_base[clip + 0x69] & 7)]++; if (R32(clip + 0x3C)) s_cst[12]++; if (R32(M + 0x678)) s_cst[13]++;
        if (cnt > 1 && cnt < 64) { const uint32_t k = crng() % 4; for (uint32_t i = 0; i < cnt && k; i++) { const uint32_t z = crng() % 6; CF(tab + i * 4, z < 2 ? 0 : z == 2 ? 1 : z == 3 && k == 2 ? -f1() : f1()); } if (crng() % 9 == 0) CW(clip + 0x4C, 0); if (crng() % 12 == 0) CW(clip + 0x3C, 0x12345678); }
        if (R32(M + 0x610) && R32(R32(M + 0x610) + 0x14)) s_cst[14]++;
    }
}
static void ch_test(const ppu_context& c0, int k)
{
    const int N = atoi(getenv("PPU_REPLAY_CHR")); s_cs = 0x51ED270B1D3F7A11ull * (k + 3) + (getenv("PPU_REPLAY_SEED") ? strtoull(getenv("PPU_REPLAY_SEED"), 0, 0) * 7919 : 0); const uint32_t toc = (uint32_t)c0.gpr[2], CK = R32(R32(toc - 0x7F98) - 0x8000);
    const std::vector<ChIt> I = ch_items(c0); alignas(16) ppu_context c; std::vector<uint32_t> Ms, evs; for (auto& t : I) if (t.fn == 0x4BBFA8) if (const uint32_t M = R32(t.obj + 0x160)) { Ms.push_back(M); if (R32(M + 0x678)) evs.push_back(M + 0x674); }
    fprintf(stderr, "[CHR] m%d: %zu items, %zu animated, %zu with events\n", k, I.size(), Ms.size(), evs.size());
    const int rep = s_rep; for (int round = 0; round <= N; round++) { if (round) s_rep = 0; for (size_t i = 0; i < Ms.size(); i++) {
        const uint32_t M = Ms[i]; s_idx = (int)i + round * 1000; s_what = round ? "changed" : "recorded"; dead_fill(c0); if (round) { ch_mess(M, (int32_t)R32(CK + 4), evs); }
        c = c0; c.gpr[1] -= 0x800; c.gpr[3] = M; c.lr = 0x28390; ch_cmp(0x26970, c); finish(); } }
    s_rep = rep; fprintf(stderr, "[CHR] m%d clips: none %u, single %u, several %u, timed %u; kinds", k, s_cst[0], s_cst[1], s_cst[2], s_cst[3]); for (int i = 0; i < 8; i++) fprintf(stderr, " %d:%u", i, s_cst[4 + i]); fprintf(stderr, "; extra part %u, events %u, joints %u\n", s_cst[12], s_cst[13], s_cst[14]);
}
/* PPU_REPLAY_CHR2=<rounds>: everything else, on every item of the lists (whole step) and on its parts with changed inputs */
static void ch_hist(const char* n, const std::map<uint32_t, unsigned>& h) { std::vector<std::pair<unsigned, uint32_t>> v; for (auto& x : h) v.push_back({ x.second, x.first }); std::sort(v.rbegin(), v.rend()); fprintf(stderr, "[CHR2] %s:", n); for (size_t i = 0; i < v.size() && i < 9; i++) fprintf(stderr, " %06X x%u", v[i].second, v[i].first); fprintf(stderr, "\n"); }
static float cf(float a) { return ((int)(crng() % 200001) - 100000) * 1e-5f * a; }
static void c_rot(uint32_t a, float sc, float skew)   /* a turned matrix with a size, perhaps not at right angles */
{
    float q[4], n = 0; for (float& x : q) { x = cf(1); n += x * x; } if (n < 1e-6f) { q[0] = 1; n = 1; } n = 1 / sqrtf(n); for (float& x : q) x *= n; const float x = q[0], y = q[1], z = q[2], w = q[3];
    const float m[9] = { 1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y) };
    for (int i = 0; i < 3; i++) { const float s = sc * (crng() % 3 ? 1 : 1 + cf(0.5f)); for (int j = 0; j < 3; j++) CF(a + 16 * i + 4 * j, m[3 * i + j] * s + cf(skew)); CF(a + 16 * i + 12, 0); } for (int j = 0; j < 3; j++) CF(a + 48 + 4 * j, cf(2000)); CF(a + 60, 1);
}
static bool c_sane(uint32_t m) { for (int i = 0; i < 16; i++) { const float f = CR(m + 4 * i); if (!(fabsf(f) < 1e5f)) return false; } const float a = CR(m) * CR(m) + CR(m + 4) * CR(m + 4) + CR(m + 8) * CR(m + 8); return a > 0.01f && a < 100; }
static void ch_test2(const ppu_context& c0, int k)
{
    const int N = atoi(getenv("PPU_REPLAY_CHR2")); s_cs = 0x2545F4914F6CDD1Dull * (k + 5) + (getenv("PPU_REPLAY_SEED") ? strtoull(getenv("PPU_REPLAY_SEED"), 0, 0) * 104729 : 0);
    const std::vector<ChIt> I = ch_items(c0); alignas(16) ppu_context c; std::map<uint32_t, std::map<uint32_t, unsigned>> H; std::vector<ChIt> J; std::vector<uint32_t> An; unsigned done[2] = {};
    for (auto& t : I) { if (t.fn != 0x4BBFA8 && t.fn != 0x4D1288 && t.fn != 0x497638) continue; J.push_back(t); const uint32_t vt = R32(t.obj); for (uint32_t s : { 0x08u, 0x40u, 0x50u, 0x60u, 0x70u, 0x80u, 0x8Cu, 0x90u, 0xCCu }) if (s != 0xCC || t.fn == 0x4BBFA8) H[(t.fn == 0x4BBFA8 ? 0x1000u : t.fn == 0x4D1288 ? 0x2000u : 0x3000u) + s][R32(R32(vt + s))]++;
        if (const uint32_t b = R32(t.obj + 0xF4)) for (uint32_t s : { 0x08u, 0x0Cu, 0x10u }) H[0x4000 + s][R32(R32(R32(b) + s))]++; if (t.fn == 0x4BBFA8 && R32(t.obj + 0x160) && R32(t.obj + 0xF8)) An.push_back(t.obj); }
    for (auto& h : H) { char n[40]; snprintf(n, 40, "m%d %s slot %02X", k, h.first < 0x2000 ? "4BBFA8" : h.first < 0x3000 ? "4D1288" : h.first < 0x4000 ? "497638" : "body", h.first & 0xFFF); ch_hist(n, h.second); }
    fprintf(stderr, "[CHR2] m%d: %zu items, %zu with joints\n", k, J.size(), An.size());
    auto at = [&](uint32_t fn, uint32_t r3) { c = c0; c.gpr[1] -= 0x800; c.gpr[3] = r3; (void)fn; }; const int rep = s_rep; s_nanok = s_nanok2 = true;
    for (int round = 0; round <= N; round++) { if (round) s_rep = 0; for (size_t i = 0; i < J.size(); i++) {
        const uint32_t o = J[i].obj; s_idx = (int)i + round * 10000; s_what = round ? "changed" : "recorded"; dead_fill(c0); const uint32_t b = R32(o + 0xF4), M = R32(o + 0x160);
        auto change = [&] { if (!round) return; if (crng() % 3 == 0) CW(o + 0xA8, crng() % 3 - 1); if (crng() % 4 == 0) CW(o + 0x60, R32(o + 0x1C) || crng() % 2 ? ~0u : crng() % 8); if (b) for (int j = 0; j < 3; j++) { CF(b + 0x10 + 4 * j, cf(30)); CF(b + 0x20 + 4 * j, crng() % 5 ? cf(20) : 0); }
            if (crng() % 3 == 0 && !An.empty()) { const uint32_t p = An[crng() % An.size()]; if (p != o) { CW(o + 0x1C, p); vm_base[o + 0x64] = crng() % 5 != 0; const uint32_t j = crng() % 3 ? crng() % 8 : ~0u; CW(o + 0x60, c_sane(R32(p + 0xF8) + (j + 1) * 64) ? j : ~0u); if (!c_sane(R32(p + 0xF8))) CW(o + 0x1C, 0); } }
            if (M && crng() % 3 == 0) { CW(M + 0x628, crng() % 3); if (crng() % 3 == 0) CW(M + 0x610, 0); } const uint32_t L = o + 0x138, n = R32(L + 4); if (J[i].fn == 0x4BBFA8 && n < 64) for (uint32_t j = 0; j < n; j++) { const uint32_t e = R32(L) + j * 0xC0; if (crng() % 2) CW(e + 0xA4, 0); if (crng() % 5 == 0) vm_base[e + 0xAC] ^= 1; if (const uint32_t d = R32(e + 0x90)) { vm_base[d + 0xB0] = crng() & 1; vm_base[d + 0xB1] = crng() & 1; } } };
        auto run = [&](uint32_t fn, uint32_t r3) { change(); at(fn, r3); ch_cmp(fn, c); finish(); };
        if (M && J[i].fn == 0x4BBFA8) for (int j = 0; j < 3; j++) {   /* asked again: the job queue sleeps, its job is not done yet, or is done */
            const uint32_t Q = R32(R32(R32((uint32_t)c0.gpr[2] - 0x7950) - 0x7FF8)), t = R32(M + 0x690); auto set = [&] { vm_base[M + 0x694] = 1; if (j) { CW(Q + 0xCC, 1); CW(Q + 0xC4, j == 1 ? (t >> 16) - 1 : (t >> 16) + 2); CW(Q + 0xC8, j == 1 ? 0 : (t >> 16) + 1); if (j == 1 && !(t >> 16)) CW(M + 0x690, 0x10000), CW(Q + 0xC4, 0); } };
            change(); set(); at(0, M); ch_cmp(0x285A0, c); finish(); change(); set(); at(0, J[i].item); ch_cmp(0x4BBFA8, c); finish();
            if (!round) { set(); at(0, M + 0x684); s_deep = 1; func_004015D8(&c); drain_r(&c); s_deep = 0; done[(c.gpr[3] & 0xFF) != 0]++; finish(); } }
        run(J[i].fn, J[i].item); if (round > 2 && round % 3) continue;
        run(0x355188, o); run(0x355280, o); run(0x3582E0, o); run(0x354D88, o); run(0x355420, o); run(0x3546A0, o); if (R32(R32(R32(o) + 0x90)) == 0x219BA8) run(0x219BA8, o); if (J[i].fn == 0x4BBFA8) { run(0x202E98, o + 0x120); run(0x202D00, o + 0x120); run(0x280E28, o); if (const uint32_t p = R32(o + 0x11C)) run(0x114250, p); if (M) run(0x285A0, M); }
        if (R32(R32(R32(o) + 0xEC)) == 0x284BC8 && R32(o + 0xF8)) for (int j = 0; j < 4; j++) {   /* the joints follow their object */
            change(); if (j || round) { c_rot(o + 0xB0, 1 + cf(0.5f), crng() % 3 ? 0 : 0.2f); if (crng() % 3 == 0) c_rot(R32(o + 0xF8), 1 + cf(0.5f), 0.2f); } if (crng() % 9) CW(o + 0x250, 0); if (round && crng() % 9 == 0) CW(o + 0xFC, crng() % 4); at(0, o); ch_cmp(0x284BC8, c); finish(); }
        if (J[i].fn == 0x497638) { change(); const uint32_t T = R32(o + 0x14), p = R32(o + 0x1E0); auto any = [&](uint32_t a) { const uint32_t h = crng() % 8; if (h == 0) CW(a, (uint32_t)crng() & 0xBFFFFFFF); else if (h == 1) CW(a, crng() % 2 << 31); else CF(a, cf(h < 5 ? 1 : 3000)); };
            if (round && T && p) { CW(T + 0xC4, crng() % 5); for (uint32_t a : { o + 0x1D0, o + 0xD0, T + 0x90, T + 0xB0, T + 0xC0 - 0xC, T + 0x140, T + 0x150 - 0xC }) for (int j = 0; j < 4; j++) if (a + 4 * j != T + 0xC4) any(a + 4 * j); } at(0, o); c.gpr[4] = p + 0x70; if (T && p) ch_cmp(0xC1620, c); finish(); }
        change(); at(0, o); { float v[4] = { cf(3000), cf(3000), cf(300), cf(2) }; uint32_t u[4]; memcpy(u, v, 16); for (uint32_t& x : u) x = _byteswap_ulong(x); memcpy(&c.vr[2], u, 16); } c.gpr[4] = crng() % 4 ? ~0ull : 0; ch_cmp(0x353A80, c); finish();
        change(); if (round) for (int j = 0; j < 4; j++) { CF(o + 0x80 + 4 * j, cf(1)); CF(o + 0x70 + 4 * j, 1 + cf(0.5f)); } at(0, (uint32_t)c0.gpr[1] - 0x700); c.gpr[4] = o; ch_cmp(0x3559D0, c); finish();
        change(); at(0, (uint32_t)c0.gpr[1] - 0x700); c.gpr[4] = o; c.gpr[5] = ~0ull; ch_cmp(0x355B10, c); finish();
        { const uint32_t m = (uint32_t)c0.gpr[1] - 0x780, how = crng(); c_rot(m, how % 5 == 0 ? 1 : 1 + cf(0.9f), how / 5 % 4 == 0 ? 0.3f : 0); if (how % 37 == 0) for (int j = 0; j < 16; j += 4) CW(m + 16 + j, 0); at(0, m); c.gpr[4] = how / 20 % 2 ? m + 0x40 : 0; c.gpr[5] = how / 40 % 5 == 0 ? 0 : how / 40 % 5 == 1 ? m : m + 0x50; c.gpr[6] = how / 200 % 2 ? m + 0x90 : 0; ch_cmp(0x3814A0, c); finish(); }
    } }
    s_rep = rep; s_nanok = s_nanok2 = false; fprintf(stderr, "[CHR2] m%d: asked again: %u done, %u not yet\n", k, done[1], done[0]); fprintf(stderr, "[CHR2] m%d: %u words broken numbers in both\n", k, s_nans);
}
