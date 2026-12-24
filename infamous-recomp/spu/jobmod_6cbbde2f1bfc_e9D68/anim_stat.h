/* ANIM_STAT=1 (offline replays): time and number of every animation command, printed at the end */
#pragma once
static int s_an_on = -1; static unsigned long long s_an_t[64], s_an_n[64], s_an_w[64], s_an_last; static int s_an_op = -1;
static void an_print(void)
{
    unsigned long long T = 0; for (int i = 0; i < 64; i++) T += s_an_t[i];
    fprintf(stderr, "[ANIM] command: count, cycles each, share\n");
    for (;;) { int b = -1; for (int i = 0; i < 64; i++) if (s_an_n[i] && (b < 0 || s_an_t[i] > s_an_t[b])) b = i; if (b < 0) break;
        fprintf(stderr, "[ANIM] %2d  n %7llu  %7llu cyc  %5.1f%%  args %llu\n", b, s_an_n[b], s_an_t[b] / s_an_n[b], 100.0 * (double)s_an_t[b] / (double)T, s_an_w[b] / s_an_n[b]); s_an_n[b] = 0; }
}
static __attribute__((noinline)) void an_stat(spu_context* ctx)
{
    if (s_an_on < 0) { const char* e = getenv("ANIM_STAT"); s_an_on = e && *e == '1'; if (s_an_on) atexit(an_print); }
    if (!s_an_on) return;
    const unsigned long long t = __rdtsc(); if (s_an_op >= 0) { unsigned long long d = t - s_an_last; if (d < 2000000) { s_an_t[s_an_op] += d; s_an_n[s_an_op]++; } }
    const uint32_t p = ctx->gpr[81]._u32[0] & 0x3FFFE; uint8_t op, a1; { const uint8_t* q = ctx->ls + p; op = q[1]; a1 = q[3]; }
    s_an_op = op < 62 ? op : 62; s_an_w[s_an_op] += a1; s_an_last = __rdtsc();
}
#define ANIM_STAT(ctx) do { if (__builtin_expect(s_an_on != 0, 0)) an_stat(ctx); } while (0)
