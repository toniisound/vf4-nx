/* vf4-nx: the GPU renderer (M2), upstream's runtime/host/gpu_render.c on
 * deko3d: draws the scenes view.c hands over (view.h, view_gpu_frame) by the
 * software rasterizer's rules, at a multiple of the game's 640 x 480. The
 * machine's thread no longer rasterizes the picture: it only copies the
 * frame (nx_gpu_submit) and goes on. Not drawn (as upstream without them):
 * ambient occlusion, ray tracing; the translucent list's volumes. */
#ifndef VF4NX_GPU_H
#define VF4NX_GPU_H

#include <deko3d.h>

struct view_gpu_frame;

/* the main thread, after the device and queue are made; 0 or -1 */
int nx_gpu_init(DkDevice dev, DkQueue queue);
/* view.c's hook (game_machine_gpu), on the machine's thread: the frame is copied */
void nx_gpu_submit(const struct view_gpu_frame *f);
/* the main thread, the queue idle: records the newest frame waiting into
 * cmd, at scale (1..3) times its size. Returns the picture (the last one
 * drawn, or NULL before the first) and its size; *serial changes when the
 * picture's image is made again (its descriptor must be written again) */
const DkImage *nx_gpu_draw(DkCmdBuf cmd, unsigned height, unsigned *w, unsigned *h, unsigned *serial, unsigned *frame);
/* the main thread, after the queue has run what nx_gpu_draw recorded: a
 * picture that was asked to be saved (nx_gpu_shot) is written */
void nx_gpu_after(void);
/* any thread: the pictures of vertical blanks first..first+n-1 drawn are
 * saved as PPM files, path_fmt with the vertical blank (%u) */
void nx_gpu_shot(unsigned first, unsigned n, const char *path_fmt);
/* frames drawn, handed over, never drawn (a newer one came first) */
void nx_gpu_stats(unsigned *drawn, unsigned *submitted, unsigned *replaced);
/* any thread: every frame drawn is checked first on the CPU (indices and ranges the GPU
 * would read out of its buffers); what is wrong goes to the log, the first 60 lines */
void nx_gpu_check(int on);
/* any thread, before the first frame: a scene's parts switched on one after another
 * (background, geometry, pixel shader, textures, shadows, translucent), 120 frames each */
void nx_gpu_stage(int on);
/* what the last frame recorded was (for the log when the GPU fails) */
const char *nx_gpu_last(void);
/* the main thread, after nx_gpu_after: 1 when a new frame's scene time is known (*ms, GPU
 * milliseconds by its timestamps); *ms the last one known (< 0: none yet) */
int nx_gpu_busy(double *ms);
void nx_gpu_quit(void);

#endif
