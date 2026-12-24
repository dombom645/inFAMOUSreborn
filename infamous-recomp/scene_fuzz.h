/* Included by ppu_replay.cpp only. PPU_REPLAY_VARY=<n>: each recorded call of the functions in main_scene.h and main_list.h again with n invented situations */
static unsigned s_vout[8];
static void vary_test(const ppu_context& c0, uint32_t fa, int idx)
{
    static uint64_t sd = 0; if (!sd) { const char* q = getenv("PPU_REPLAY_M"); sd = 0xA0761D6478BD642Full + (uint64_t)(q ? atoi(q) + 1 : 1) * 0x9E3779B97F4A7C15ull * 1000003 + (getenv("PPU_REPLAY_SEED") ? strtoull(getenv("PPU_REPLAY_SEED"), 0, 0) * 7919 : 0); }
    auto rng = [&]() { uint64_t z = (sd += 0x9E3779B97F4A7C15ull); z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return (uint32_t)((z ^ (z >> 31)) >> 16); };
    auto pm = [&]() { return (double)rng() / 2147483648.0 - 1.0; }; auto RF = [](uint32_t a) { uint32_t u = R32(a); float f; memcpy(&f, &u, 4); return f; }; auto WF = [](uint32_t a, double d) { const float f = (float)d; uint32_t u; memcpy(&u, &f, 4); vm_write32(a, u); };
    auto R8 = [](uint32_t a) { return (uint32_t)vm_base[a]; }; auto W8 = [](uint32_t a, uint32_t v) { vm_base[a] = (uint8_t)v; }; auto W16 = [](uint32_t a, uint32_t v) { vm_base[a] = (uint8_t)(v >> 8); vm_base[a + 1] = (uint8_t)v; }; auto R16 = [](uint32_t a) { return (uint32_t)vm_base[a] << 8 | vm_base[a + 1]; };
    const NatEntry* e = nat_find(fa); struct G { static Fn& a() { static Fn x; return x; } static Fn& b() { static Fn x; return x; } static void o(ppu_context* c) { s_deep = 1; a()(c); s_deep = 0; } static void n(ppu_context* c) { s_deep = 2; b()(c); s_deep = 0; } };
    G::a() = e->orig; G::b() = e->neu; const int N = atoi(getenv("PPU_REPLAY_VARY")), rep = s_rep; s_rep = 0; s_what = "invented"; const uint32_t toc = (uint32_t)c0.gpr[2];
    for (int t = 0; t < N; t++) {
        s_idx = idx * 10000 + t; s_tick++; alignas(16) ppu_context c = c0; const uint32_t mix = rng(); const double size = mix % 3 == 0 ? 200 : mix % 3 == 1 ? 3000 : 40000;
        if (fa == 0x114F60 || fa == 0x14C6F0) {
            const uint32_t V = (uint32_t)c.gpr[4]; std::vector<uint32_t> parts; static const uint32_t fl[] = { 1, 2, 4, 0x21, 0x24, 7, 0x20, 3, 6 }; if (rng() % 3 == 0) vm_write32(V + 0x284, fl[rng() % 9]);
            if (fa == 0x14C6F0) parts.push_back((uint32_t)c.gpr[3]);
            else {
                const uint32_t O = (uint32_t)c.gpr[3], o = R32(O + 4), m = R32(O), cam = R32(V + 0x2E0); const uint32_t n = R32(O + (R8(O + 0x96) ? 0xC : 0x24)); for (uint32_t i = 0; i < n && i < 64; i++) parts.push_back(R32(R32(O + 0x20) + i * 32 + 0x10));
                if (rng() % 2) W16(O + 0x92, 0xFFFF); W8(V + 0x2C0, rng() % 5 == 0); W8(O + 0x99, rng() % 5 == 0); if (rng() % 40 == 0) W8(O + 0x98, 0);
                if (rng() % 2) for (int i = 0; i < 3; i++) WF(cam + 0x9B0 + 4 * i, RF(o + 0xE0 + 4 * i) + pm() * size); if (rng() % 3 == 0) WF(cam + 0x2A8, .3 + 3 * fabs(pm())); if (rng() % 2) { W8(O + 0x2E, rng() % 2 ? 0 : rng() % 7); W8(O + 0x2F, rng() % 7); }
                if (rng() % 2) { for (int i = 0; i < 3; i++) W16(m + 0x68 + 2 * i, rng() % 9 ? 0x4000 + rng() % 0x2000 + (rng() & 0x8000) : rng() % 0x400); W16(m + 0x6E, rng() % 3 == 0 ? 0 : rng() % 30 == 0 ? rng() : 0x4000 + rng() % 0x2800); }
                if (rng() % 2) for (int i = 0; i < 12; i++) if (i % 4 != 3) WF(o + 0xB0 + 4 * i, RF(o + 0xB0 + 4 * i) * (1 + pm() * .5) + pm() * .3); if (rng() % 200 == 0) for (int i = 0; i < 12; i++) WF(o + 0xB0 + 4 * i, 0);
                if (rng() % 3 == 0) { double b[3]; for (int i = 0; i < 3; i++) { b[i] = RF(o + 0xE0 + 4 * i) + pm() * size * .1; WF(O + 0x50 + 4 * i, b[i]); WF(O + 0x60 + 4 * i, b[i] + fabs(pm()) * size * .3); } }
                std::vector<uint32_t> T; std::vector<uint32_t> st{ R32(V + 0x804) }; while (!st.empty() && T.size() < 60) { const uint32_t q = st.back(); st.pop_back(); if (!q || std::find(T.begin(), T.end(), q) != T.end()) continue; T.push_back(q); st.push_back(R32(q + 0x10)); st.push_back(R32(q + 0x14)); }
                if (rng() % 4) for (size_t i = 0; i < T.size(); i++) {
                    double v[3], l = 0; for (int k = 0; k < 3; k++) { v[k] = pm(); l += v[k] * v[k]; } l = sqrt(l); double d = 0; for (int k = 0; k < 3; k++) { WF(T[i] + 4 * k, v[k] / l); d += v[k] / l * RF(o + 0xE0 + 4 * k); } WF(T[i] + 12, d + pm() * (mix % 2 ? 300 : 3000));
                    for (int k = 0; k < 2; k++) vm_write32(T[i] + 0x10 + 4 * k, i + 1 >= T.size() || rng() % 4 == 0 ? 0 : T[i + 1 + rng() % (T.size() - i - 1)]); }
                if (rng() % 30 == 0) c.gpr[6] = 1 + rng() % 3;
            }
            for (uint32_t p : parts) { if (rng() % 2) continue;
                const uint32_t mesh = R32(p + 0x10), M = R32(mesh + 0x14), set = R32(mesh + 0x18) * 20 + R32(M + 0x78), ob = R32(R32(p + 4) + 4), q = R32(p + 0xC); std::vector<uint8_t> have; for (int i = 0; i < 20; i++) if (R8(set + i) != 0xFF) have.push_back((uint8_t)R8(set + i));
                if (fa == 0x114F60) { W8(R32(p + 4) + 0x99, rng() % 3 == 0); if (rng() % 2) { W8(q + 0xC, rng() % 2 ? 0 : rng() % 7); W8(q + 0xD, rng() % 7); } if (rng() % 9 == 0) W16(q + 6, rng() % 8); }
                if (!have.empty()) for (int i = 0; i < 20; i++) if (rng() % 3 == 0) W8(set + i, rng() % 3 ? have[rng() % have.size()] : 0xFF);
                if (ob) { if (rng() % 4 == 0) W8(ob + 0x28C, rng() % 2); if (rng() % 4 == 0) vm_write32(R32(R32(toc - 0x7DD4) - 0x7FB4) + 0x1A58, ob); for (uint32_t z = R32(ob + 0x25C), k = 0; z && k < 20; z = R32(z + 0x4C), k++) { if (rng() % 2) vm_write32(z + 0x44, rng() % 2 ? 0xFFFFFFFFu : R32(R32(p + 0xC))); if (rng() % 2) vm_write32(z + 0x40, rng() % 5 - 1); W8(z + 0x3D, rng() % 2); } }
            }
        } else if (fa == 0x2AF2F8 || fa == 0x3305E0) {
            const uint32_t T = (uint32_t)c.gpr[3], L = (uint32_t)c.gpr[fa == 0x2AF2F8 ? 4 : 5], s = R32(T + 0x148) + 0x20; std::vector<uint32_t> q; for (uint32_t z = R32(L + 0x80); z && q.size() < 4000; z = R32(z + 0x94)) q.push_back(z);
            if (!q.empty() && rng() % 8) { const uint32_t z = q[rng() % q.size()]; const double r = RF(z + 0x8C) + RF(s + 12); for (int i = 0; i < 3; i++) WF(s + 4 * i, RF(z + 0x80 + 4 * i) + pm() * r * (mix % 5 ? .7 : 1.5)); }
            for (int k = 0; k < 6 && !q.empty(); k++) { const uint32_t z = q[rng() % q.size()], w = R32(z + 0xA0); if (w && rng() % 2) vm_write32(w + 0x60, R32(w + 0x60) ^ 1); }
            if (fa == 0x3305E0) { if (rng() % 9 == 0) c.gpr[4] = 1; const uint32_t x = R32(L + 0xA8); if (x && rng() % 5) vm_write32(x + 0x150, rng() % 7 ? 0u - rng() % 2 : 1); if (rng() % 3 == 0) { const uint32_t a = R32(T + 0x2E0) + rng() % 8 * 0x280 + 8, b = R32(T + 0x2E0) + rng() % 8 * 0x280 + 8; vm_write32(a, rng() % 2 ? R32(b) : 0); } }
        } else if (fa == 0x2BA8B0) {
            const uint32_t P = (uint32_t)c.gpr[3], K = R32(toc - 0x7BC0), now = R32(R32(K - 0x7FD4) + 4); std::vector<uint32_t> o; for (uint32_t z = R32(P + 0x14); z && o.size() < 200; z = R32(z + 0xF18)) o.push_back(z);
            for (uint32_t q = R32(P + 8); q; q = R32(q + 0x168)) { if (rng() % 4 == 0) vm_write32(q + 0x140, now + rng() % 9 - 4); if (rng() % 4 == 0) vm_write32(q + 0x160, now - rng() % 6000); if (rng() % 3 == 0) WF(q + 0xBC, 200 + fabs(pm()) * 4000); if (R32(q + 0x14) && rng() % 5 == 0) W8(R32(q + 0x14) + 0xAC, rng() % 2);
                if (!o.empty() && rng() % 2) { const uint32_t b = R32(o[rng() % o.size()] + 0x14); vm_write32(q + 0x140, now + 100); if (b) for (int i = 0; i < 3; i++) WF(q + 0x150 + 4 * i, RF(b + 0xE0 + 4 * i) + pm() * 2500); } }
            if (rng() % 5 == 0) vm_write32(P + 0x1C, rng() % 24);
        } else if (fa == 0x41AA70) {
            const uint32_t g = (uint32_t)c.gpr[3], S = (uint32_t)c.gpr[4], cur = R32(g + 8); W16(S, rng() % (rng() % 3 ? 40 : 240)); W16(S + 2, rng()); W16(S + 0x12, (rng() % 64) * 4 + 20); if (rng() % 8 == 0 && R32(g + 4) > cur) vm_write32(g + 4, cur + (rng() % 300) * 4 < R32(g + 4) ? cur + (rng() % 300) * 4 : R32(g + 4));
        }
        const Stat was = S[fa]; compare(fa, G::o, G::n, e->ret, &c); s_vout[S[fa].crash != was.crash ? 0 : e->ret ? 1 + (c.gpr[3] & 1) : 3]++; finish(); }
    s_rep = rep;
}
