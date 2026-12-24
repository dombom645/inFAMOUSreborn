/* Included by ppu_replay.cpp only. PPU_REPLAY_SCRIPT=<ticks>: the script machine (main_script.h) on every image: the frame's event walk
 * func_0006C9A0 starts the scripts, old and new, all memory compared; then again from the state it leaves. 1st use: PPU_REPLAY_SCRIPT_N=1 counts the instructions. */
void func_0006C9A0(ppu_context*); void func_000E3718(ppu_context*); extern "C" int g_spawn_on; extern double g_script_us; extern unsigned g_script_pauses; void sc_test(int, uint32_t*); void func_00098090_pause(ppu_context*); extern int g_script_off; extern uint32_t g_script_cnt[256], g_script_trace, g_script_nat;
static void script_test(const ppu_context& c0, int k)
{
    const int ticks = atoi(getenv("PPU_REPLAY_SCRIPT")); alignas(16) static ppu_context c;
    struct G {   /* one frame's event walk (func_00192C90 at 192EB0): next tick, 1/60 s later */
        static void step(ppu_context* c) { const uint32_t toc = (uint32_t)c->gpr[2], a = R32(toc - 0x7F1C), tk = R32(a - 0x8000), clk = R32(a - 0x7FD0); uint32_t u = R32(a - 0x7FFC); float f; memcpy(&f, &u, 4);
            vm_write32(tk, R32(tk) + 1); if (f > 0) for (int o = 4; o <= 0x24; o += 0x20) vm_write32(clk + o, R32(clk + o) + (uint32_t)(int)(1.0f / 60 / f)); c->gpr[3] = R32(R32(toc - 0x7D48) - 0x7FF8); c->lr = 0x192EB0; }
        static void o(ppu_context* c) { step(c); g_script_off = 1; func_0006C9A0(c); drain_r(c); g_script_off = 0; } static void n(ppu_context* c) { step(c); func_0006C9A0(c); drain_r(c); } };
    if (getenv("PPU_REPLAY_SCRIPT_N")) { g_script_trace = 1; g_spawn_on = 1; c = c0; c.gpr[1] -= 0x800; bool ok = true; for (int t = 0; ok && t < ticks; t++) { c = c0; c.gpr[1] -= 0x800; ok = safe_call(G::o, &c); } uint32_t n = 0; for (uint32_t x : g_script_cnt) n += x; fprintf(stderr, "[SCRIPT] m%d: %s, %u instructions:", k, ok ? "ran" : "crashed", n); if (!ok) fprintf(stderr, " (code %X rip %llX addr %llX)", s_xcode, s_xrip, s_xaddr);
        for (int t = 0; t < 60; t++) { int b = 0; for (int i = 0; i < 256; i++) if (g_script_cnt[i] > g_script_cnt[b]) b = i; if (!g_script_cnt[b]) break; fprintf(stderr, " %02X:%u", b, g_script_cnt[b]); g_script_cnt[b] = 0; } fprintf(stderr, "\n"); g_script_trace = 0; g_spawn_on = 0; finish(); return; }
    if (const char* e = getenv("PPU_REPLAY_SCRIPT_PAUSE")) {   /* with MAIN_NATIVE=2: scripts that pause after e microseconds, in the middle of compared runs */
        const uint32_t p0 = g_script_pauses; g_script_us = atof(e); sc_test(getenv("PPU_REPLAY_SCRIPT_OLD") != nullptr, nullptr);
        for (int t = 0; t < ticks; t++) { c = c0; c.gpr[1] -= 0x800; const bool res = safe_call([](ppu_context* q) { q->lr = 0x192EB0; func_000E3718(q); drain_r(q); }, &c); c = c0; c.gpr[1] -= 0x800; if (!res || !safe_call(G::n, &c)) { fprintf(stderr, "[SCRIPT] crash\n"); break; }
            uint32_t th = 0; sc_test(getenv("PPU_REPLAY_SCRIPT_OLD") != nullptr, &th); if (th && g_spawn_on < 12) { ppu_context m = c0; m.gpr[3] = th; func_00098090_pause(&m); } }
        fprintf(stderr, "[SCRIPT] m%d: %d ticks, %u pauses, %d scripts marked\n", k, ticks, g_script_pauses - p0, g_spawn_on); finish(); return; }
    const uint32_t n0 = g_script_nat; c = c0; c.gpr[1] -= 0x800; const uint64_t sp = c.gpr[1];
    for (int t = 0; t < ticks; t++) { s_idx = t; s_what = "tick"; c = c0; c.gpr[1] = sp; compare(0x6C9A0, G::o, G::n, 0, &c); }
    fprintf(stderr, "[SCRIPT] m%d: %d ticks, %u instructions done by the new loop in all runs\n", k, ticks, g_script_nat - n0); finish();
}
