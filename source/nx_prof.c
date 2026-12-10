/* vf4-nx: the sampling profiler (nx_prof.h).
 *
 * Its thread (core 2, above the machine's priority) sleeps 1 ms, pauses the
 * machine's thread, reads its context and resumes it. Counts by address in
 * two open hash tables (pc, and lr: the caller of a leaf), written as text:
 *   samples <n> missed <n> full <n> seconds <s>
 *   P <offset hex> <count>
 *   L <offset hex> <count>
 * Offsets from _start (the ELF is linked at 0). */
#include "nx_prof.h"

#include <stdio.h>
#include <string.h>

#define SLOTS (1u << 16)
#define WRITE_EVERY 20000                /* samples (about 20 s) */

typedef struct {
    u32 off, n;
} slot;

extern void _start(void);             /* the image's first byte (__start__ is absolute: not relocated) */

static slot pc_tab[SLOTS], lr_tab[SLOTS];
static Thread th;
static Handle target;
static volatile int running, enabled;
static u64 samples, missed, full, t0;
static volatile u64 cost_sum, cost_most, cost_n;   /* ticks the machine's thread was held, per sample */
static char out_path[128];

static void count(slot *t, u64 addr)
{
    u64 off = addr - (u64)(uintptr_t)&_start;
    if (off >= 0xffffffffu)
        off = 0xffffffffu;               /* outside the image (the kernel's or a library's mapping) */
    u32 o = (u32)off;
    u32 h = (o >> 2) * 2654435761u;
    for (u32 i = 0; i < 64; i++) {
        slot *s = &t[(h + i) & (SLOTS - 1)];
        if (s->n && s->off == o) {
            s->n++;
            return;
        }
        if (!s->n) {
            s->off = o;
            s->n = 1;
            return;
        }
    }
    full++;
}

static void write_out(void)
{
    FILE *f = fopen(out_path, "w");
    if (!f)
        return;
    double secs = (double)(armGetSystemTick() - t0) / (double)armGetSystemTickFreq();
    fprintf(f, "samples %llu missed %llu full %llu seconds %.1f\n", (unsigned long long)samples,
            (unsigned long long)missed, (unsigned long long)full, secs);
    for (u32 i = 0; i < SLOTS; i++)
        if (pc_tab[i].n)
            fprintf(f, "P %x %u\n", pc_tab[i].off, pc_tab[i].n);
    for (u32 i = 0; i < SLOTS; i++)
        if (lr_tab[i].n)
            fprintf(f, "L %x %u\n", lr_tab[i].off, lr_tab[i].n);
    fclose(f);
}

static void prof_main(void *arg)
{
    (void)arg;
    ThreadContext ctx;
    u64 since = 0;
    while (running) {
        svcSleepThread(1000000);
        if (!enabled)
            continue;
        u64 c0 = armGetSystemTick();
        if (R_FAILED(svcSetThreadActivity(target, ThreadActivity_Paused))) {
            missed++;
            continue;
        }
        Result rc = svcGetThreadContext3(&ctx, target);
        svcSetThreadActivity(target, ThreadActivity_Runnable);
        u64 c = armGetSystemTick() - c0;
        cost_sum += c;
        if (c > cost_most)
            cost_most = c;
        cost_n++;
        if (R_FAILED(rc)) {
            missed++;
            continue;
        }
        count(pc_tab, ctx.pc.x);
        count(lr_tab, ctx.lr);
        samples++;
        if (++since >= WRITE_EVERY) {
            since = 0;
            write_out();
        }
    }
    write_out();
}

void nx_prof_start(Handle thread, const char *path)
{
    target = thread;
    snprintf(out_path, sizeof out_path, "%s", path);
    t0 = armGetSystemTick();
    running = 1;
    if (R_FAILED(threadCreate(&th, prof_main, NULL, NULL, 0x8000, 0x2B, 2)) || R_FAILED(threadStart(&th))) {
        running = 0;
        printf("vf4-nx: the profiler could not start\n");
        return;
    }
    printf("vf4-nx: profiling the machine's thread into %s\n", path);
}

void nx_prof_enable(void)
{
    if (!enabled)
        t0 = armGetSystemTick();
    enabled = 1;
}

int nx_prof_cost(double *avg_us, double *most_us, unsigned *n)
{
    u64 k = cost_n, sum = cost_sum, most = cost_most;
    cost_n = cost_sum = cost_most = 0;
    if (!k)
        return 0;
    double f = 1e6 / (double)armGetSystemTickFreq();
    *avg_us = (double)sum * f / (double)k;
    *most_us = (double)most * f;
    *n = (unsigned)k;
    return 1;
}

void nx_prof_stop(void)
{
    if (!running)
        return;
    running = 0;
    threadWaitForExit(&th);
    threadClose(&th);
}
