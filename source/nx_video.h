/* vf4-nx: the screen, with deko3d.
 *
 * Two ways to the picture:
 *   GPU (M2, the default): view.c hands each scene over (nx_gpu.c draws it
 *     at the quick menu's height, fixed or dynamic by the GPU's time, nx_menu.h);
 *     the machine's thread rasterizes nothing.
 *   CPU (M1): the machine's software picture (game_frame_fn's rgb, 640 x
 *     480, 3 bytes a pixel) is uploaded into a texture.
 * Either is drawn 4:3 in the middle of the 1280 x 720 screen, with the
 * overlay line (the frames a second) over its top left corner and the quick
 * menu's panel (while it is open) in the middle. */
#ifndef VF4NX_VIDEO_H
#define VF4NX_VIDEO_H

int  nx_video_init(int gpu);           /* 0, or -1 (gpu: nx_gpu.c draws) */
/* any thread: a new software picture (copied); w is 640 */
void nx_video_picture(const unsigned char *rgb, int w, int h);
/* any thread: a line drawn at the top left of the picture from now on
 * (digits, '.', '-', ' ', F P S), or NULL: none. Copied. */
void nx_video_overlay(const char *text);
/* any thread: the screens shown from now on, n of them, saved as PPM files
 * (path_fmt with a counter, %u) */
void nx_video_shot(unsigned n, const char *path_fmt);
/* the main thread: draws the newest picture and presents (waits for vsync);
 * 0, or -1 once the GPU has failed (said in the log: deko3d's error, the
 * frame it was drawing); then nothing more is drawn */
int  nx_video_present(void);
void nx_video_quit(void);

#endif
