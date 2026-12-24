/* Included by ppu_replay.cpp only. PPU_REPLAY_ANIM=1: main_anim.h on every character's animation list in the image.
 * a) as recorded: slot picker with and without the guard, all memory compared   b) a state started 40 times without being ended (every slot
 * stays protected): the original and the new code, list intact after each step?  c) then ended and started 40 times more */
void func_00025C88(ppu_context*); void func_00025F30(ppu_context*); void func_000259A0(ppu_context*); void func_00025C88_nat(ppu_context*); void func_00025F30_nat(ppu_context*); void func_000259A0_nat(ppu_context*); extern unsigned g_anim_saved, g_anim_off;
static bool an_whole(uint32_t M)   /* 16 slots, each once, back links right */
{
    uint32_t seen = 0, n = 0; for (int l = 0; l < 2; l++) { uint32_t prev = 0; for (uint32_t e = R32(M + (l ? 0x620 : 0x618)); e; prev = e, e = R32(e + 8)) { const uint32_t i = (e - M - 0x10) / 0x60; if (e - M - 0x10 >= 0x600 || (e - M - 0x10) % 0x60 || seen >> i & 1 || R32(e + 12) != prev) return false; seen |= 1u << i; n++; } if (R32(M + (l ? 0x624 : 0x61C)) != prev) return false; }
    return n == 16;
}
static void anim_test(const ppu_context& c0, int k)
{
    std::vector<uint32_t> L; for (uint32_t p = 0x40000; p < 0x50000; p++) if (s_state[p]) for (uint32_t a = p << 12; a < (p + 1) << 12; a += 4) { const uint32_t e = R32(a), M = a - 0x618; if (e - M - 0x10 < 0x600 && (e - M - 0x10) % 0x60 == 0 && s_state[M >> 12] && s_state[(M + 0x6A8) >> 12] && an_whole(M)) L.push_back(M); }
    unsigned bad[2] = {}, crash[2] = {}, steps[2] = {}, full = 0, gave = 0, endbad = 0; alignas(16) static ppu_context c; auto set = [&](uint32_t M, uint32_t st, uint32_t f) { c = c0; c.gpr[1] = c0.gpr[1] - 0x800; c.gpr[3] = M; c.gpr[4] = st; c.gpr[5] = f; c.lr = 0x10; };
    struct G { static void o(ppu_context* c) { func_00025C88(c); drain_r(c); } static void n(ppu_context* c) { func_00025C88_nat(c); drain_r(c); } };
    for (size_t i = 0; i < L.size(); i++) {
        const uint32_t M = L[i], e = R32(M + 0x618), st = R32(e + 4); if (!st || !R32(st + 0x1C)) continue; s_idx = (int)i; s_what = "slot"; if (!R32(M + 0x620)) full++;
        set(M, st, 0); compare(0x25C88, G::o, G::n, 1, &c); finish();
        for (int v = 0; v < 2; v++) {
            const unsigned was = g_anim_saved; bool ok = true; g_anim_off = !v;
            for (int s = 0; s < 40 && ok; s++) { set(M, st, 0); steps[v]++; if (!safe_call(v ? func_00025F30_nat : func_00025F30, &c)) { crash[v]++; ok = false; } else if (!an_whole(M)) { bad[v]++; ok = false; } }
            if (v && ok) { gave += g_anim_saved - was; for (int s = 0; s < 40 && ok; s++) { set(M, st, 0); if (!safe_call(func_000259A0_nat, &c) || !an_whole(M)) ok = false; set(M, st, 0); if (ok && (!safe_call(func_00025F30_nat, &c) || !an_whole(M))) ok = false; } endbad += !ok; }
            g_anim_off = 0; finish(); }
    }
    fprintf(stderr, "[ANIM] m%d: %zu lists, %u full; started over and over: original %u lists wrecked, %u crashes in %u starts; new %u wrecked, %u crashes in %u starts, %u slots given back, %u failed afterwards\n", k, L.size(), full, bad[0], crash[0], steps[0], bad[1], crash[1], steps[1], gave, endbad);
}
