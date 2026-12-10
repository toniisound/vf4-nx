/* vf4-nx: the quick menu (R3), as in doa2u-nx: player 1's R3 opens and
 * closes it (not with L3 held: L3 + R3 is the service switch). Two rows:
 *   GRAPHICS  Dynamic (the GPU's picture from 360 to 720 lines, the highest
 *             the GPU holds), or held at one height (960 2x .. 360);
 *   FPS       the frame counter in the corner.
 * Up/down picks the row, left/right its value, applied at once. While it is
 * open player 1's controls do not reach the game. Closing it saves the
 * choices into settings.txt (main.c, nx_menu_take_save).
 *
 * nx_menu_pad runs under nx_input's lock (either thread); the rest is read
 * from any thread (single words). */
#ifndef VF4NX_MENU_H
#define VF4NX_MENU_H

#include <switch.h>

#define NX_MENU_DYN_LOW 360u             /* the dynamic resolution's heights: lowest, highest */
#define NX_MENU_DYN_HIGH 720u

/* height 0: Dynamic, else one of the menu's heights (another: the nearest) */
void nx_menu_init(unsigned height, int fps);
/* player 1's pad: its buttons now and those just pressed; 1 while the menu is open */
int nx_menu_pad(u64 held, u64 down);
int nx_menu_is_open(void);
unsigned nx_menu_height(void);           /* 0: Dynamic, else the height held */
int nx_menu_fps(void);
void nx_menu_set_fps(int on);
int nx_menu_take_save(void);             /* 1 once after the menu has closed */
/* the panel's lines (at most max, each at most NX_MENU_COLS characters) and the selected
 * one; now_height: the 3D's height in use, busy_ms the GPU's time a frame (< 0: unknown) */
#define NX_MENU_COLS 56
int nx_menu_lines(char lines[][NX_MENU_COLS + 1], int max, int *selected, unsigned now_height, double busy_ms);

#endif
