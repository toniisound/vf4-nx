/* vf4-nx: a sampling profiler for the machine's thread (settings.txt
 * profile=1). About a thousand times a second another thread pauses it,
 * reads its pc and lr, and lets it go; the counts go to
 * sdmc:/switch/vf4-nx/profile.txt every 20 s and at the end, as offsets in
 * the image, which tools/profile.py names with build/vf4-nx.elf. */
#ifndef VF4NX_PROF_H
#define VF4NX_PROF_H

#include <switch.h>

void nx_prof_start(Handle thread, const char *path);   /* the thread to watch */
void nx_prof_enable(void);                              /* the counting starts (before: nothing counted) */
/* the samples since the last call: how long each held the machine's thread
 * (pause, context, resume), on average and at most, microseconds; 0: none */
int nx_prof_cost(double *avg_us, double *most_us, unsigned *n);
void nx_prof_stop(void);                                /* the last counts written */

#endif
