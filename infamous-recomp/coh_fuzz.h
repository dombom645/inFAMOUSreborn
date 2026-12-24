/* Included by ppu_replay.cpp only. PPU_REPLAY_COH=1: the short way of stores to SPU-reserved lines (spu_coh_store_quick) against vm_write32 & co.
 * a) every flag value, width and place in the line: memory, texture page stamp, reservation of a waiting SPU context
 * b) four threads change one line at the same time (two the way an SPU does: read the line, change its own word, write all 128 bytes back under the lock): no change may be lost */
#include <atomic>
#include <thread>
#include "spu_context.h"
extern "C" { extern unsigned char g_v243a_stflag[]; extern uint32_t* volatile g_texsf_pg; extern volatile uint32_t g_texsf_stamp; extern volatile int g_coh_quick; extern volatile int s_coh_armed; extern unsigned char s_coh_bitmap[];
int ppu_store_way(uint32_t, uint32_t); void spu_coh_reserve(spu_context*, uint32_t); void spu_coh_unregister(spu_context*); void spu_lockline_lock_ea(uint32_t); void spu_lockline_unlock_ea(uint32_t); void spu_coh_notify_write(uint32_t); }
static void coh_put(uint32_t a, uint64_t v, int w) { static const auto b = [](uint64_t x) { return (uint32_t)x; }; if (w == 1) ppu_slow_w8(a, (uint8_t)v); else if (w == 2) ppu_slow_w16(a, (uint16_t)v); else if (w == 4) ppu_slow_w32(a, b(v)); else if (w == 8) ppu_slow_w64(a, v); else { alignas(16) uint64_t q[2] = { v, ~v }; ppu_slow_stvx16(a, q); } }
static int coh_test(uint32_t S)
{
    static spu_context X, Y; X.spu_id = 1; Y.spu_id = 2; uint32_t* const pg0 = g_texsf_pg; static uint32_t* pg = (uint32_t*)calloc(1u << 20, 4); g_texsf_pg = pg; g_texsf_stamp = 100;
    unsigned n = 0, bad = 0, way[2][3] = {}; uint32_t seed = 12345; auto rnd = [&] { seed ^= seed << 13; seed ^= seed >> 17; return seed ^= seed << 5; }; const int W[5] = { 1, 2, 4, 8, 16 };
    for (int it = 0; it < 400000; it++) {
        const int f = (const int[]){ 0, 1, 10, 11, 5, 15, 3, 2 }[rnd() % 8], w = W[rnd() % 5]; const uint32_t line = S + 0x4000 + (rnd() % 64) * 128; uint32_t a = line + (rnd() & 127); a &= ~(uint32_t)(w - 1); if (rnd() % 16 == 0 && w > 1 && w < 16) a = line + 128 - w / 2;
        const uint64_t v = (uint64_t)rnd() << 32 | rnd(); const uint32_t st = 90 + rnd() % 20; const int rx = rnd() % 3, ry = rnd() % 3; uint8_t r[2][256]; uint32_t o[2][5];
        uint8_t before[256]; for (int i = 0; i < 256; i++) before[i] = (uint8_t)rnd();
        for (int k = 0; k < 2; k++) {
            g_coh_quick = k; g_v243a_stflag[line >> 7] = (unsigned char)(f & ~1); g_v243a_stflag[(line >> 7) + 1] = 0; s_coh_bitmap[line >> 10] &= (unsigned char)~(1u << ((line >> 7) & 7)); memcpy(vm_base + line, before, 256); pg[line >> 12] = st;
            X.event_status = Y.event_status = 0; X.resv_valid = Y.resv_valid = 0;
            if (f & 1) { spu_coh_reserve(nullptr, line); g_v243a_stflag[line >> 7] |= 1; if (rx) { X.resv_ea = rx == 1 ? line : line + 0x2000; X.resv_valid = 1; spu_coh_reserve(&X, X.resv_ea); } if (ry) { Y.resv_ea = ry == 1 ? line : line + 0x2000; Y.resv_valid = 1; spu_coh_reserve(&Y, Y.resv_ea); } }
            way[k][ppu_store_way(a, w)]++; coh_put(a, v, w); memcpy(r[k], vm_base + line, 256); o[k][0] = pg[line >> 12]; o[k][1] = X.event_status; o[k][2] = X.resv_valid; o[k][3] = Y.event_status; o[k][4] = Y.resv_valid; }
        n++; if (memcmp(r[0], r[1], 256) || memcmp(o[0], o[1], sizeof o[0])) { if (bad++ < 8) fprintf(stderr, "[COH] flags %d width %d at +%u: memory %s, stamp %u/%u (was %u), X %X %u / %X %u\n", f, w, a - line, memcmp(r[0], r[1], 256) ? "DIFFERS" : "same", o[0][0], o[1][0], st, o[0][1], o[0][2], o[1][1], o[1][2]); }
    }
    spu_coh_unregister(&X); spu_coh_unregister(&Y); g_coh_quick = 1;
    const uint32_t L = S + 0x8000; memset(vm_base + L, 0, 128); spu_coh_reserve(nullptr, L); g_v243a_stflag[L >> 7] = 1; const uint32_t N = 3000000; std::atomic<unsigned> lost{ 0 }; std::atomic<int> go{ 0 };
    auto ppu = [&](int id) { while (!go) _mm_pause(); for (uint32_t i = 1; i <= N; i++) { ppu_slow_w32(L + 4 * id, i); uint32_t x; memcpy(&x, vm_base + L + 4 * id, 4); if (_byteswap_ulong(x) != i) lost++; } };
    auto spu = [&](int id) { while (!go) _mm_pause(); uint8_t q[128]; for (uint32_t i = 1; i <= N / 4; i++) { spu_lockline_lock_ea(L); memcpy(q, vm_base + L, 128); const uint32_t x = _byteswap_ulong(i); memcpy(q + 64 + 4 * id, &x, 4); memcpy(vm_base + L, q, 128); spu_coh_notify_write(L); spu_lockline_unlock_ea(L); uint32_t y; memcpy(&y, vm_base + L + 64 + 4 * id, 4); if (y != x) lost++; } };
    { std::thread t1(ppu, 0), t2(ppu, 1), t3(spu, 0), t4(spu, 1); go = 1; t1.join(); t2.join(); t3.join(); t4.join(); }
    double ns[2]; for (int r = 0; r < 6; r++) { const int k = r & 1; g_coh_quick = k; LARGE_INTEGER q0, q1, fq; QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&q0); for (uint32_t i = 0; i < 20000000; i++) ppu_slow_w32(L + (i & 31) * 4, i); QueryPerformanceCounter(&q1); const double t = (q1.QuadPart - q0.QuadPart) * 1e9 / fq.QuadPart / 2e7; if (r < 2 || t < ns[k]) ns[k] = t; }
    g_coh_quick = 1; g_texsf_pg = pg0; fprintf(stderr, "[COH] %u stores compared (short way with lock %u, before %u), %u differ; 4 threads on one line: %u stores lost; one store %.1f -> %.1f ns\n", n, way[1][2], way[0][2], bad, lost.load(), ns[0], ns[1]);
    return bad || lost ? 1 : 0;
}
