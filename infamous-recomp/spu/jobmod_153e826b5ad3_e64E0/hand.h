/* local: hand-written routines of jobmod_153e826b5ad3 (the scan / lightning particle job). mk_hand.py puts them in
 * place of the generated inline copies in native_gen.h, at every call site where the registers they produce cover
 * everything the generated copy left behind that is still read (spu_live.py). Each one is exact to the lift: same
 * results, same local-store writes (the dead stack below r1 aside). */
#pragma once

static inline uint32_t s153_rd32(const uint8_t* ls, uint32_t a) { uint32_t v; memcpy(&v, ls + a, 4); return __builtin_bswap32(v); }
static inline void s153_wr32(uint8_t* ls, uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(ls + a, &v, 4); }
static inline uint32_t s153_lcg(uint32_t x) { return x * 1664525u + 1013904223u; }

/* 0xA6C8: rand(). Numerical Recipes LCG on all four lanes of the seed quad at 0xAA60, shuffled through a 32-entry
 * Bays-Durham table at 0xB300 (filled on the first call after srand: flag byte 0xB2E0). Returns in r3 the quad
 * that starts at table word j (j = last output & 31) masked to 30 bits; that quad is the new last output (0xB2F0),
 * and table word j becomes lane 0 of the stepped seed. */
static inline void s153_rand(spu_context* ctx, u128* r3)
{
    uint8_t* ls = ctx->ls;
    uint32_t s[4], last[4], q[4];
    for (int i = 0; i < 4; i++) s[i] = s153_rd32(ls, 0xAA60 + 4 * i);
    if (ls[0xB2E0] == 0) {
        for (int k = 0; k < 8; k++) for (int i = 0; i < 4; i++) s[i] = s153_lcg(s[i]);
        for (int k = 0; k < 32; k++) { for (int i = 0; i < 4; i++) s[i] = s153_lcg(s[i]); s153_wr32(ls, 0xB300 + 4 * k, s[0]); }
        for (int i = 0; i < 4; i++) s153_wr32(ls, 0xB2E0 + 4 * i, 0x01000000u);
        for (int i = 0; i < 4; i++) last[i] = s153_rd32(ls, 0xB370 + 4 * ((i + 3) & 3));   /* rotqbyi 12 */
    } else {
        for (int i = 0; i < 4; i++) last[i] = s153_rd32(ls, 0xB2F0 + 4 * i);
    }
    const uint32_t j = last[0] & 31, qa = 0xB300 + 4 * (j & ~3u), sh = j & 3;
    for (int i = 0; i < 4; i++) q[i] = s153_rd32(ls, qa + 4 * ((i + sh) & 3));            /* rotqby 4*(j&3) */
    for (int i = 0; i < 4; i++) s[i] = s153_lcg(s[i]);
    for (int i = 0; i < 4; i++) {
        r3->_u32[i] = q[i] & 0x3FFFFFFFu;
        s153_wr32(ls, 0xB2F0 + 4 * i, q[i]);
        s153_wr32(ls, 0xAA60 + 4 * i, s[i]);
    }
    s153_wr32(ls, 0xB300 + 4 * j, s[0]);
}

/* 0xA818: srand(r3). The whole r3 quad becomes the seed; the table is refilled on the next rand(). */
static inline void s153_srand(spu_context* ctx, u128 r3)
{
    for (int i = 0; i < 4; i++) { s153_wr32(ctx->ls, 0xAA60 + 4 * i, r3._u32[i]); s153_wr32(ctx->ls, 0xB2E0 + 4 * i, 0); }
}
