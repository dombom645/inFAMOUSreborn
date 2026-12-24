/* native.h -- local: the sampler for compressed (.xvag / ADPCM) sounds of the mixer (w3, module 203).
 * INJECT 0x00007F80 SAMPLER_BUFS
 * INJECT_LABEL 0x00007F80 SAMPLER_BUFS_L
 * INJECT 0x0000BC80 SAMPLER_DECODE
 * (0x7F80 is a function of its own in one build of the lifted code, and merged into 0x7E18 in the other)
 *
 * The "crackle": up to four voices share a job. Each has a buffer for 1024 decoded samples (pitch 4 at most); right before
 * it lie the 32 slots with the samples left over from its last block. The decoder works in groups of 28 samples and runs all
 * four voices for as many groups as the longest one needs. A voice near pitch 4 needs 37 groups = 1036 samples: every voice
 * then writes 12 samples too many, over the left-over samples of the next one. Heard with a pitch-4 sound next to the combat
 * music: 6 and 2 wrong samples at the start of two blocks out of seven, for as long as that sound plays.
 * Here each buffer gets 64 bytes (16 samples) more, if the scratch stack has room for them; nothing else changes.
 * AUDIO_MUSICBUF=0: off. */
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static volatile int s_sampler_on = -1; static volatile long s_sampler_over, s_sampler_noroom;
static inline uint32_t sampler_w(const spu_context* ctx, uint32_t a) { uint32_t v; memcpy(&v, ctx->ls + a, 4); return __builtin_bswap32(v); }
/* 0x7F80: r80 = bytes per voice, r97 = four times that, both just computed; r97 also goes to the matching release */
static __attribute__((noinline)) void sampler_bufs(spu_context* ctx)
{
    if (s_sampler_on < 0) { const char* e = getenv("AUDIO_MUSICBUF"); s_sampler_on = !(e && *e == '0'); }
    if (!s_sampler_on || ctx->gpr[16]._u32[0]) return;                    /* r16: this kind of data needs no buffer */
    const uint32_t cap = sampler_w(ctx, 0x16F20), al = sampler_w(ctx, 0x16F24), used = sampler_w(ctx, 0x16F1C);
    const uint32_t want = (ctx->gpr[97]._u32[0] + 256u + al - 1u) & (0u - al);
    if (used > cap || want > cap - used) { if (!__atomic_fetch_add(&s_sampler_noroom, 1, __ATOMIC_RELAXED)) fprintf(stderr, "[MUSICBUF] no room for the longer buffers (%u of %u used, %u wanted)\n", used, cap, want); return; }
    for (int i = 0; i < 4; i++) { ctx->gpr[80]._u32[i] += 64u; ctx->gpr[97]._u32[i] += 256u; }
}
/* 0xBC80: r11..r14 = groups of 28 samples per voice */
static __attribute__((noinline)) void sampler_decode(spu_context* ctx)
{
    int m = 0; for (int r = 11; r <= 14; r++) { const int v = (int)ctx->gpr[r]._u32[0]; if (v > m) m = v; }
    if (m * 28 <= 1024) return;
    const long n = __atomic_add_fetch(&s_sampler_over, 1, __ATOMIC_RELAXED);
    if (!(n & (n - 1))) fprintf(stderr, "[MUSICBUF] %ld blocks decoded past 1024 samples (%d this time), longer buffers %s\n", n, m * 28, s_sampler_on ? "on" : "off");
}
#define SAMPLER_BUFS(ctx) sampler_bufs(ctx)
#define SAMPLER_BUFS_L(ctx) do { ctx->gpr[16] = r16; ctx->gpr[80] = r80; ctx->gpr[97] = r97; sampler_bufs(ctx); r80 = ctx->gpr[80]; r97 = ctx->gpr[97]; } while (0)
#define SAMPLER_DECODE(ctx) sampler_decode(ctx)
