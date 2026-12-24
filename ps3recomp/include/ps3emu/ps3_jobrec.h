/* ps3_jobrec.h -- local: records real SPU jobs for offline tests, and replays them without the game.
 *
 * Recording: SPU_JOBREC=<folder> and a LIVE_AB setting that contains `rec` (ps3_lab.h). While that setting is in force
 * a random sample of the jobs (modules 200 and up) is written to <folder>/<module id>.sjr: the whole SPU state and
 * local store at the job's entry, every MFC command, atomic and channel read with its data, the state at the end.
 *   SPU_JOBREC_ROUND=<n>  jobs per module each time the setting comes round, default 6
 *   SPU_JOBREC_MAX=<n>    jobs per module in all, default 300
 * Replay: SPU_JOBREPLAY=<file.sjr>[;<file>...] inFamousRecomp.exe <elf> runs every job in the files against the
 * recording (no guest memory, no window), compares each command and the final local store, prints the result, exits.
 *   SPU_JOBREPLAY_LS=0    do not compare the final local store and registers (rewritten jobs leave other scratch data)
 * File format: see spu_jobrec.c. Game data: never commit the files. */
#ifndef PS3_JOBREC_H
#define PS3_JOBREC_H
#ifdef __cplusplus
extern "C" {
#endif
extern volatile int g_spu_jobrec_on;      /* the recording setting is in force, or a recorded job still runs */
void ps3_jobrec_arm(int on);              /* ps3_lab.c, between two frames */
int  ps3_jobrec_replay_main(void);        /* 0 = SPU_JOBREPLAY not set; else 1 + number of jobs that differ */
#ifdef __cplusplus
}
#endif
#endif
