/* spu_llrec.h -- local (2026-12-15): runtime side of the lock-line natives (spu_native.h, SPU_NATIVE_HOOK_LL).
 *
 * Check mode (SPU_NATIVE=2) runs the original function for real and records every GETLLAR / PUTLLC it issues
 * (spu_channels.c, spu_wrch_impl): the line that landed in local store (GETLLAR) or the line offered (PUTLLC), and
 * the status. The native then runs dry on the same input and takes its lines and statuses from the record, in order,
 * instead of guest memory, so the comparison stays exact when the original retried or looped. Plain GETs of up to
 * 128 bytes through the DMA lane (spu_dmalane.h) are recorded and replayed the same way: the dry run's GET takes the
 * bytes the original's GET got, not guest memory as it is a moment later (a job list another lane is appending to). */
#ifndef SPU_LLREC_H
#define SPU_LLREC_H
#include "spu_context.h"

#define SPU_LLREC_MAX 24
typedef struct spu_llrec { uint32_t cmd, ea, stat; uint8_t line[128]; } spu_llrec;
typedef struct spu_llrec_log { int mode, n, i, bad, over; spu_llrec r[SPU_LLREC_MAX]; } spu_llrec_log;   /* mode 1 record, 2 replay */
extern volatile int g_spu_llrec_on;                   /* 1 once a check has armed recording: one global test per atomic */
extern SPU_THREAD_LOCAL spu_llrec_log* g_spu_llrec;   /* this thread's log while a check runs, else NULL */
void spu_llrec_note(spu_context* ctx, uint32_t cmd);
/* a DMA-lane GET while g_spu_llrec_on: 1 = done here (recorded after the copy, or replayed), 0 = copy as usual */
int  spu_llrec_get(spu_context* ctx, uint32_t ea, uint8_t* ls, const uint8_t* mem, uint32_t size);
/* 1 = the natives may run: PS3_FAST_RUNTIME, and none of the diagnostics they leave out is set (checked once). */
int  spu_ll_native_ok(void);
/* the GETLLAR spin backoff, with the same per-thread state as the runtime's GETLLARs (line = the snapshot just taken) */
void spu_ll_backoff(spu_context* ctx, uint32_t ea, const uint8_t* line);
/* 1 = a GETLLAR of `line` at ea now would count as an identical re-poll there (and may wait) */
int  spu_ll_backoff_same(uint32_t ea, const uint8_t* line);

/* LLSTAT=1 (local, diagnostic): where the lock-line natives' time goes. One 128-byte block per SPU host thread
 * (no shared counter lines); the PMPROF=2 sampler thread (spurs_policy.c) prints an [LLSTAT] line per window. */
enum { LLS_T_CLAIM, LLS_T_XCHG8, LLS_T_CAS8, LLS_N_CLAIM, LLS_N_XCHG8, LLS_N_CAS8, LLS_T_LOCK, LLS_N_LOCK,
       LLS_T_BACKOFF, LLS_N_LLAR_FULL, LLS_N_LLAR_REPOLL, LLS_N_PUT_OK, LLS_N_PUT_FAIL, LLS_N_RMW_OK, LLS_N_RMW_FAIL,
       LLS_N_RMW_SLOW, LLS_N_CLAIM_JOB, LLS_N_CLAIM_NONE, LLS_N_GET, LLS_T_LOCK_SLOW, LLS_N };
#define SPU_LLSTAT_SLOTS 64
typedef struct spu_llstat { volatile unsigned long long v[LLS_N]; unsigned long long pad[32 - LLS_N]; } spu_llstat;
extern int g_spu_llstat_on;
extern spu_llstat g_spu_llstat[SPU_LLSTAT_SLOTS];
spu_llstat* spu_llstat_slot(void);                     /* this thread's block (assigned on first use) */
#endif
