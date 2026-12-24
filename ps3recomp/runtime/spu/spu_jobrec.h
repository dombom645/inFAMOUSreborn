/* spu_jobrec.h -- local: hooks of the job recorder (include/ps3emu/ps3_jobrec.h) */
#ifndef SPU_JOBREC_H
#define SPU_JOBREC_H
#include "ps3emu/ps3_jobrec.h"
#include "spu_context.h"
typedef struct spu_jobrec_run spu_jobrec_run;
extern SPU_THREAD_LOCAL spu_jobrec_run* t_spu_jobrec;   /* this lane's job is recorded or replayed */
extern int g_spu_jobrec_mem;                            /* replay: guest memory holds what the job fetches */
#define SPU_JOBREC_HERE() (__builtin_expect(g_spu_jobrec_on, 0) && t_spu_jobrec)
void spu_jobrec_begin(spu_context* ctx, int wid);
void spu_jobrec_end(spu_context* ctx, int how);         /* 0 returned, 1 next job, 2 end of the lane's run */
/* around one channel write; pre returns 1 when the replay did the work */
int  spu_jobrec_wr_pre(spu_context* ctx, uint32_t ch, uint32_t v);
void spu_jobrec_wr_post(spu_context* ctx, uint32_t ch, uint32_t v);
/* a channel read / count: 1 = replayed into *v */
int  spu_jobrec_rd_pre(spu_context* ctx, uint32_t ch, int count, uint32_t* v);
void spu_jobrec_rd_post(spu_context* ctx, uint32_t ch, int count, uint32_t v);
#endif
