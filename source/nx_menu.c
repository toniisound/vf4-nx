/* vf4-nx: the quick menu (nx_menu.h). */
#include "nx_menu.h"

#include <stdio.h>

/* the fixed heights, highest first; 960 is the picture at 2x, shown at 720 (supersampled) */
static const unsigned heights[] = { 960, 720, 648, 576, 504, 480, 432, 360 };
#define NHEIGHTS (int)(sizeof heights / sizeof heights[0])

static volatile int open_, row, choice, fps_on, save_due;   /* choice 0: Dynamic, i + 1: heights[i] */

void nx_menu_init(unsigned height, int fps)
{
    choice = 0;
    if (height) {
        int best = 0;
        for (int i = 1; i < NHEIGHTS; i++) {
            unsigned d = heights[i] > height ? heights[i] - height : height - heights[i];
            unsigned db = heights[best] > height ? heights[best] - height : height - heights[best];
            if (d < db)
                best = i;
        }
        choice = best + 1;
    }
    fps_on = fps != 0;
}

int nx_menu_pad(u64 held, u64 down)
{
    if ((down & HidNpadButton_StickR) && !(held & HidNpadButton_StickL)) {
        open_ = !open_;
        if (!open_)
            save_due = 1;
        return open_;
    }
    if (!open_)
        return 0;
    if (down & (HidNpadButton_Up | HidNpadButton_StickLUp))
        row = 0;
    if (down & (HidNpadButton_Down | HidNpadButton_StickLDown))
        row = 1;
    int step = (down & (HidNpadButton_Left | HidNpadButton_StickLLeft))     ? -1
               : (down & (HidNpadButton_Right | HidNpadButton_StickLRight)) ? 1
                                                                            : 0;
    if (!step)
        return 1;
    if (row == 0) {
        /* the order shown: Dynamic, then the heights from the highest */
        int next = choice + step;
        if (next >= 0 && next <= NHEIGHTS) {
            choice = next;
            if (next)
                printf("vf4-nx: quick menu: graphics held at %u lines\n", heights[next - 1]);
            else
                printf("vf4-nx: quick menu: graphics dynamic\n");
        }
    } else {
        fps_on = !fps_on;
    }
    return 1;
}

int nx_menu_is_open(void) { return open_; }
unsigned nx_menu_height(void) { return choice ? heights[choice - 1] : 0; }
int nx_menu_fps(void) { return fps_on; }
void nx_menu_set_fps(int on) { fps_on = on != 0; }

int nx_menu_take_save(void)
{
    if (!save_due)
        return 0;
    save_due = 0;
    return 1;
}

int nx_menu_lines(char lines[][NX_MENU_COLS + 1], int max, int *selected, unsigned now_height, double busy_ms)
{
    if (max < 7)
        return 0;
    char graphics[16];
    if (choice)
        snprintf(graphics, sizeof graphics, "%uP", heights[choice - 1]);
    else
        snprintf(graphics, sizeof graphics, "DYNAMIC");
    const char *names[2] = { "GRAPHICS", "FPS" };
    const char *values[2] = { graphics, fps_on ? "ON" : "OFF" };
    int n = 0;
    snprintf(lines[n++], NX_MENU_COLS + 1, "QUICK MENU");
    for (int r = 0; r < 2; r++) {
        if (row == r)
            snprintf(lines[n++], NX_MENU_COLS + 1, "> %-10s < %s >", names[r], values[r]);
        else
            snprintf(lines[n++], NX_MENU_COLS + 1, "  %-10s   %s", names[r], values[r]);
    }
    *selected = 1 + row;
    lines[n++][0] = 0;
    if (row == 0) {
        if (!choice)
            snprintf(lines[n++], NX_MENU_COLS + 1, "DYNAMIC: %uP TO %uP, THE HIGHEST THE GPU HOLDS", NX_MENU_DYN_LOW,
                     NX_MENU_DYN_HIGH);
        else if (heights[choice - 1] > 720)
            snprintf(lines[n++], NX_MENU_COLS + 1, "%s: 2X, SHOWN AT 720P (SUPERSAMPLED)", graphics);
        else
            snprintf(lines[n++], NX_MENU_COLS + 1, "THE 3D HELD AT %s", graphics);
        if (busy_ms >= 0)
            snprintf(lines[n++], NX_MENU_COLS + 1, "3D NOW AT %uP (GPU %.1f MS A FRAME)", now_height, busy_ms);
        else
            snprintf(lines[n++], NX_MENU_COLS + 1, "3D NOW AT %uP", now_height);
    } else {
        snprintf(lines[n++], NX_MENU_COLS + 1, "THE FRAME COUNTER IN THE CORNER");
        lines[n++][0] = 0;
    }
    snprintf(lines[n++], NX_MENU_COLS + 1, "UP/DOWN: ROW  LEFT/RIGHT: CHANGE  R3: CLOSE (SAVED)");
    return n;
}
