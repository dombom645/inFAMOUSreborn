/* native.h -- local: the voice player of the sound mixer (w3, module 204).
 * INJECT 0x00004080 VOICE_ENTER
 * INJECT 0x00011010 VOICE_PUT
 * NATIVE 0x0000CAF8 nat_4437_synth 0x120
 *   (the decoder's synthesis: synth.h)
 *
 * The "chirp": when the game takes a voice over for a new sound, the new volume and pitch reach this job at once, but the
 * restart with the new sample comes 2..9 blocks later. Until then the job goes on playing the OLD sample, at the new
 * sound's volume. The old one is often the blink beep of an explosive that ran on silently: 10-25 ms of a 5 kHz tone.
 * In that state (voice on, the sample in the header is not the one in the player's state) nothing but the leftover can
 * come out, so the block goes out silent; the first one fades within 1 ms. State, timing and restart stay as they are.
 * Checked over 12 recordings (~7300 blocks): the state never occurs outside a takeover. AUDIO_TAKEOVER=0: off. */
#pragma once
#include <stdlib.h>
#include <string.h>
#include "spu_native.h"
#include "synth.h"
static SPU_THREAD_LOCAL int t_voice_quiet;          /* 0 as is, 1 fade out, 2 silent */
static volatile uint8_t s_voice_was[1024];          /* per voice: its last block was already a leftover */
static inline uint32_t voice_w(const spu_context* ctx, uint32_t a) { uint32_t v; memcpy(&v, ctx->ls + a, 4); return __builtin_bswap32(v); }
static __attribute__((noinline)) void voice_enter(spu_context* ctx)
{
    static int on = -1; if (on < 0) { const char* e = getenv("AUDIO_TAKEOVER"); on = !(e && *e == '0'); }
    const uint32_t k = (voice_w(ctx, 0x1D004) >> 9) & 1023u;
    const int left = on && voice_w(ctx, 0x1D000) && voice_w(ctx, 0x1C820) != voice_w(ctx, 0x1D030);
    t_voice_quiet = left ? 1 + s_voice_was[k] : 0;
    s_voice_was[k] = (uint8_t)left;
}
static __attribute__((noinline)) void voice_put(spu_context* ctx)
{
    if (ctx->gpr[4]._u32[0] != 0x3C400u || ctx->gpr[5]._u32[0] != 0x400u) return;
    uint8_t* o = ctx->ls + 0x3C400; const int n = t_voice_quiet == 1 ? 48 : 0;
    for (int i = 0; i < n; i++) { uint32_t v; memcpy(&v, o + 4 * i, 4); v = __builtin_bswap32(v); float f; memcpy(&f, &v, 4);
                                  f *= (float)(n - i) / (float)(n + 1); memcpy(&v, &f, 4); v = __builtin_bswap32(v); memcpy(o + 4 * i, &v, 4); }
    memset(o + 4 * n, 0, 0x400 - 4 * n);
    t_voice_quiet = 0;
}
#define VOICE_ENTER(ctx) voice_enter(ctx)
#define VOICE_PUT(ctx) if (__builtin_expect(t_voice_quiet, 0)) voice_put(ctx)
