/* vf4-nx: the Switch side of the game (upstream's runtime/host/main.c is the
 * SDL3/PC one and is not ported).
 *
 * The main thread: the screen (nx_video_present, once a vsync) and the quit
 * combination. The machine's thread (64 MiB of stack, core 1): the cabinet
 * set up and run (game_machine_*), and once a vertical blank on_frame: the
 * controls, the sound, the picture, the backup, the pace.
 *
 * Files on the SD (sdmc:/switch/vf4-nx/):
 *   data/VF41_S.BIN, data/dimm.key   from tools/prepare.py (the user's set)
 *   user/backup.bin                  the cabinet's battery RAM + EEPROM
 *   user/settings.txt                optional, "key=value" lines:
 *                                      every=N  frame skip, the screen drawn
 *                                               every Nth frame (1-4, 1 default)
 *                                      renderer=gpu|cpu  the picture drawn by the GPU
 *                                               (nx_gpu.c, the default) or by the
 *                                               machine's thread (M1's software one)
 *                                      resolution=dynamic|H  the GPU's picture: 360 to
 *                                               720 lines by the GPU's time (the default),
 *                                               or held at H lines (960 720 648 576 504
 *                                               480 432 360); the quick menu (R3) sets it
 *                                               (scale=N, before 0.3.1: N x 480 lines)
 *                                      lighting=gpu|cpu  the GPU renderer's lights by its
 *                                               vertex shader (the default) or by the
 *                                               machine's thread
 *                                      fps=1  the frames a second shown from the start
 *                                               (- held 3 s or the quick menu, R3, shows
 *                                               or hides them; the menu saves it)
 *                                      shot=N  the pictures of vertical blanks N to N+2
 *                                               and the screens then saved as PPM files
 *                                      profile=N  the machine's thread sampled into
 *                                               profile.txt (tools/profile.py) from
 *                                               vertical blank N on (1: all)
 *                                      async=0  the scene's strips to the GPU on the
 *                                               machine's thread (1: on core 2, alongside)
 *                                      hash=1  the machine's RAM and CPU hashed into the
 *                                               log every 600 vertical blanks (to compare
 *                                               two builds: the run is the same each time)
 *                                      gpucheck=1  every frame for the GPU checked on the
 *                                               CPU first (indices, ranges); problems
 *                                               into the log
 *                                      language=japanese|english  the game's card and
 *                                               network messages (upstream's translation)
 *                                      detail=full|low  low leaves out the stages'
 *                                               audience and falling leaves (less work)
 *                                      gpustage=1  the GPU's scene drawn in parts, one more
 *                                               every 120 frames (to find which one fails)
 *   vf4-nx.log                       stdout and stderr
 *
 * The clocks are left alone (sys-clk sets them). - held alone 3 s shows or
 * hides the frames a second at the top left of the picture. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <switch.h>

#include "game_machine.h"
#include "nx_audio.h"
#include "nx_gpu.h"
#include "nx_input.h"
#include "nx_menu.h"
#include "nx_prof.h"
#include "nx_video.h"

void view_host_async(int on);            /* upstream/runtime/machine/view.c (patches/0003) */
unsigned long long aica_hash(void);      /* upstream/runtime/sound/aica.c (patches/0003) */

#define DIR_ROOT "sdmc:/switch/vf4-nx"
#define DIMM_PATH DIR_ROOT "/data/VF41_S.BIN"
#define KEY_PATH DIR_ROOT "/data/dimm.key"
#define USER_DIR DIR_ROOT "/user"
#define BACKUP_PATH USER_DIR "/backup.bin"
#define SETTINGS_PATH USER_DIR "/settings.txt"
#define LOG_PATH DIR_ROOT "/vf4-nx.log"
#define PROFILE_PATH DIR_ROOT "/profile.txt"

#define MACHINE_STACK (64u << 20)
#define AUDIO_MAX 4096                   /* stereo frames a vertical blank, at most (735 normally) */
#define BACKUP_EVERY 600                 /* vertical blanks: 10 s */
#define STATS_EVERY 600

static Thread machine_thread;
static volatile int machine_state;       /* 0 starting, 1 running, 2 failed to start, 3 stopped */
static volatile int quit_req;            /* the main thread wants out */
static int backup_ok = 1;                /* 0: the file there is not a backup: never written over */
static int net_first;                    /* a blank backup: the network goes off once the game made its record */

/* the pace and the measures */
static u64 tick_freq, period, due;
static u64 frame_start;                  /* tick on_frame returned: the machine's time is from it to the next call */
static u64 busy_sum, busy_most;
static unsigned busy_n, late_n;

/* the frames a second on the picture (nx_menu_fps: the quick menu, or - held 3 s) */
static int fps_on;                       /* as the machine's thread last showed it */
static int set_fps;                      /* settings.txt's fps */
static u64 fps_start;
static unsigned fps_n;
static char fps_text[16];

static short audio_buf[AUDIO_MAX * 2];

/*--- the backup ---------------------------------------------------------------*/

static void backup_write(const unsigned char *b)
{
    if (!backup_ok)
        return;
    FILE *f = fopen(BACKUP_PATH ".tmp", "wb");
    if (!f) {
        printf("vf4-nx: cannot write %s.tmp: %s\n", BACKUP_PATH, strerror(errno));
        return;
    }
    int good = fwrite(b, 1, GAME_BACKUP_SIZE, f) == GAME_BACKUP_SIZE;
    good &= fclose(f) == 0;
    remove(BACKUP_PATH);                 /* newlib's rename does not replace on the SD */
    if (!good || rename(BACKUP_PATH ".tmp", BACKUP_PATH))
        printf("vf4-nx: cannot write the backup %s\n", BACKUP_PATH);
}

/* the machine's thread: the backup into its file when it changed */
static void backup_save(void)
{
    static unsigned char b[GAME_BACKUP_SIZE];
    if (backup_ok && game_machine_backup_get(b) == 1)
        backup_write(b);
}

/* the file's bytes (free them), or NULL: a blank cabinet */
static unsigned char *backup_read(void)
{
    FILE *f = fopen(BACKUP_PATH, "rb");
    if (!f) {
        printf("vf4-nx: no backup yet (%s): the cabinet starts blank\n", BACKUP_PATH);
        return NULL;
    }
    unsigned char *b = malloc(GAME_BACKUP_SIZE + 1);
    size_t n = b ? fread(b, 1, GAME_BACKUP_SIZE + 1, f) : 0;
    fclose(f);
    if (n != GAME_BACKUP_SIZE) {
        printf("vf4-nx: %s is not a backup (%u bytes; it has %u): left alone, nothing is saved\n", BACKUP_PATH,
               (unsigned)n, GAME_BACKUP_SIZE);
        backup_ok = 0;
        free(b);
        return NULL;
    }
    printf("vf4-nx: backup loaded from %s\n", BACKUP_PATH);
    return b;
}

/*--- the settings ---------------------------------------------------------------*/

static int set_async = 1;               /* settings.txt's async */
static int set_profile, set_hash, set_cpu_picture, set_cpu_lights, set_english, set_detail_low;
static unsigned set_height;              /* resolution: 0 dynamic, else the height held */
static unsigned set_shot;

/* on the main thread, before the machine's starts */
static void settings_read(void)
{
    FILE *f = fopen(SETTINGS_PATH, "r");
    if (!f)
        return;
    char line[128];
    while (fgets(line, sizeof line, f)) {
        int v;
        char word[16];
        if (sscanf(line, " renderer = %15s", word) == 1)
            set_cpu_picture = !strcmp(word, "cpu");
        else if (sscanf(line, " lighting = %15s", word) == 1)
            set_cpu_lights = !strcmp(word, "cpu");
        else if (sscanf(line, " fps = %d", &v) == 1)
            set_fps = v != 0;
        else if (sscanf(line, " resolution = %15s", word) == 1)
            set_height = !strcmp(word, "dynamic") ? 0 : (unsigned)atoi(word);
        else if (sscanf(line, " scale = %d", &v) == 1)   /* before 0.3.1: N x 480 lines (0: dynamic now) */
            set_height = v > 0 ? 480u * (unsigned)(v > 3 ? 3 : v) : 0;
        else if (sscanf(line, " shot = %d", &v) == 1)
            set_shot = v > 0 ? (unsigned)v : 0;
        else if (sscanf(line, " hash = %d", &v) == 1)
            set_hash = v != 0;
        else if (sscanf(line, " async = %d", &v) == 1)
            set_async = v != 0;
        else if (sscanf(line, " language = %15s", word) == 1)
            set_english = !strcmp(word, "english");
        else if (sscanf(line, " detail = %15s", word) == 1)
            set_detail_low = !strcmp(word, "low");
        else if (sscanf(line, " gpustage = %d", &v) == 1)
            nx_gpu_stage(v != 0);
        else if (sscanf(line, " gpucheck = %d", &v) == 1)
            nx_gpu_check(v != 0);
        else if (sscanf(line, " profile = %d", &v) == 1)
            set_profile = v;
        else if (sscanf(line, " every = %d", &v) == 1) {
            v = v < 1 ? 1 : v > 4 ? 4 : v;
            game_machine_every(v);
            printf("vf4-nx: settings: the screen drawn every %d frame%s\n", v, v > 1 ? "s" : "");
        }
    }
    fclose(f);
}

/* the quick menu's choices into settings.txt (main thread, when it closes): its resolution and fps
 * lines are replaced (a scale line too: resolution takes its place), every other line is kept */
static void settings_save(void)
{
    char res[16];
    unsigned h = nx_menu_height();
    if (h)
        snprintf(res, sizeof res, "%u", h);
    else
        snprintf(res, sizeof res, "dynamic");
    static char out[8192];
    size_t n = 0;
    int put_res = 0, put_fps = 0;
    FILE *f = fopen(SETTINGS_PATH, "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof line, f)) {
            char key[16] = "";
            sscanf(line, " %15[a-z]", key);
            const char *repl = NULL;
            char mine[48];
            if (!strcmp(key, "resolution") || !strcmp(key, "scale")) {
                if (put_res)
                    continue;
                put_res = 1;
                snprintf(mine, sizeof mine, "resolution=%s\n", res);
                repl = mine;
            } else if (!strcmp(key, "fps")) {
                if (put_fps)
                    continue;
                put_fps = 1;
                snprintf(mine, sizeof mine, "fps=%d\n", nx_menu_fps());
                repl = mine;
            }
            const char *t = repl ? repl : line;
            size_t len = strlen(t);
            if (n + len + 64 >= sizeof out)
                break;
            memcpy(out + n, t, len);
            n += len;
            if (!repl && len && t[len - 1] != '\n')
                out[n++] = '\n';
        }
        fclose(f);
    }
    if (!put_res)
        n += (size_t)snprintf(out + n, sizeof out - n, "resolution=%s\n", res);
    if (!put_fps)
        n += (size_t)snprintf(out + n, sizeof out - n, "fps=%d\n", nx_menu_fps());
    f = fopen(SETTINGS_PATH ".tmp", "w");
    int good = f && fwrite(out, 1, n, f) == n;
    if (f)
        good &= fclose(f) == 0;
    remove(SETTINGS_PATH);               /* newlib's rename does not replace on the SD */
    if (!good || rename(SETTINGS_PATH ".tmp", SETTINGS_PATH))
        printf("vf4-nx: cannot write %s\n", SETTINGS_PATH);
    else
        printf("vf4-nx: quick menu saved: resolution=%s fps=%d\n", res, nx_menu_fps());
}

/*--- the machine's thread -------------------------------------------------------*/

static void pace(int booting)
{
    u64 now = armGetSystemTick();
    busy_sum += now - frame_start;
    if (now - frame_start > busy_most)
        busy_most = now - frame_start;
    busy_n++;

    if (booting) {                       /* the start-up before the warning screen runs as fast as it can */
        due = 0;
        return;
    }
    if (!due)
        due = now + period;
    if (now < due) {
        svcSleepThread((s64)((due - now) * 1000000000ull / tick_freq));
    } else if (now - due > 4 * period) {
        due = now;                       /* more than 4 frames late: start the schedule again */
        late_n++;
    }
    due += period;
}

static void stats(unsigned frame, int booting)
{
    static int first = 1;                /* the first after 120 vertical blanks (a crash may come before 600) */
    if (busy_n < (first ? 120u : STATS_EVERY))
        return;
    first = 0;
    double ms = (double)busy_sum * 1000.0 / (double)tick_freq / busy_n;
    double most = (double)busy_most * 1000.0 / (double)tick_freq;
    printf("vf4-nx: vblank %u%s: machine %.2f ms/frame (longest %.2f), resyncs %u, audio queued %u\n", frame,
           booting ? " (booting)" : "", ms, most, late_n, nx_audio_queued());
    if (!set_cpu_picture) {
        unsigned drawn, sub, rep;
        nx_gpu_stats(&drawn, &sub, &rep);
        printf("vf4-nx:   GPU: %u frames drawn of %u handed over (%u passed over)\n", drawn, sub, rep);
    }
    double pa, pm;
    unsigned pn;
    if (nx_prof_cost(&pa, &pm, &pn))
        printf("vf4-nx:   profiler: %u samples holding the machine %.1f us each (longest %.1f)\n", pn, pa, pm);
    fflush(stdout);
    busy_sum = busy_most = 0;
    busy_n = late_n = 0;
}

/* the vertical blanks of the last second, counted on the machine's thread */
static void fps_count(void)
{
    u64 now = armGetSystemTick();
    static int started;
    if (!started) {
        started = 1;
        fps_start = now;
    }
    if (nx_menu_fps() != fps_on) {
        fps_on = nx_menu_fps();
        fps_text[0] = 0;
        fps_start = now;
        fps_n = 0;
        nx_video_overlay(fps_on ? "FPS --" : NULL);
    }
    if (!fps_on)
        return;
    fps_n++;
    if (now - fps_start >= tick_freq) {
        double fps = (double)fps_n * (double)tick_freq / (double)(now - fps_start);
        snprintf(fps_text, sizeof fps_text, "FPS %.1f", fps);
        nx_video_overlay(fps_text);
        fps_start = now;
        fps_n = 0;
    }
}

/* the software picture of a vertical blank as a PPM file */
static void shot_soft(unsigned frame, const unsigned char *rgb, int w)
{
    char path[96];
    snprintf(path, sizeof path, DIR_ROOT "/shot_cpu_%u.ppm", frame);
    FILE *f = fopen(path, "wb");
    if (!f)
        return;
    fprintf(f, "P6\n%d %d\n255\n", w, GAME_PICTURE_H);
    fwrite(rgb, 1, (size_t)w * GAME_PICTURE_H * 3, f);
    fclose(f);
    printf("vf4-nx: picture of vertical blank %u saved (%s)\n", frame, path);
}

static void on_frame(unsigned frame, const unsigned char *rgb, int w, int booting, game_input *in)
{
    nx_input_poll(in);
    fps_count();

    unsigned n = game_machine_audio(audio_buf, AUDIO_MAX);
    nx_audio_push(audio_buf, n);

    if (rgb && set_cpu_picture)
        nx_video_picture(rgb, w, GAME_PICTURE_H);
    if (set_shot && frame >= set_shot && frame < set_shot + 3) {
        if (rgb && set_cpu_picture)
            shot_soft(frame, rgb, w);
        if (frame == set_shot)
            nx_video_shot(3, DIR_ROOT "/shot_screen_%u.ppm");
    }

    if (frame % BACKUP_EVERY == 0)
        backup_save();
    if (set_profile && frame == (unsigned)set_profile)
        nx_prof_enable();
    if (set_hash && frame % STATS_EVERY == 0)
        printf("vf4-nx: vblank %u: hash %016llx, sound %016llx\n", frame, game_machine_hash(), aica_hash());

    /* a blank backup: the game has just made its settings record with the
     * network on; it goes off in it and the board starts again, once (as
     * upstream's main.c does) */
    if (net_first && !booting) {
        net_first = 0;
        printf("vf4-nx: vblank %u: no settings record by the end of the start-up: the network stays on\n", frame);
    }
    if (net_first && !game_machine_program() && game_machine_net_ready()) {
        net_first = 0;
        printf("vf4-nx: vblank %u: settings record made; network off, the game starts again\n", frame);
        due = 0;
        game_machine_restart(GAME_COINS_FREE_PLAY, GAME_NET_OFF);   /* does not return */
    }

    if (quit_req)
        game_machine_stop();             /* asked before the run had begun: once more */
    stats(frame, booting);
    pace(booting);
    frame_start = armGetSystemTick();
}

static void machine_main(void *arg)
{
    (void)arg;
    tick_freq = armGetSystemTickFreq();
    period = tick_freq / 60;

    game_machine_cards(1);
    game_machine_region(0);              /* Japan */
    if (!set_cpu_picture) {
        game_machine_gpu(nx_gpu_submit);
        game_machine_lighting(!set_cpu_lights);
        view_host_async(set_async);
        if (!set_async)
            printf("vf4-nx: settings: the strips to the GPU on the machine's thread (async=0)\n");
    }
    if (game_machine_init(NULL, DIMM_PATH, KEY_PATH, 1, on_frame)) {
        printf("vf4-nx: the machine could not start (%s, %s)\n", DIMM_PATH, KEY_PATH);
        machine_state = 2;
        return;
    }
    game_machine_language(set_english);  /* upstream's section 141: the card and network messages */
    game_machine_detail(set_detail_low); /* section 132: low leaves out the stages' audience and leaves */
    if (set_english || set_detail_low)
        printf("vf4-nx: settings:%s%s\n", set_english ? " messages in English" : "",
               set_detail_low ? " background detail low" : "");
    unsigned char *b = backup_read();
    const char *how = game_machine_backup_put(b, GAME_COINS_FREE_PLAY);
    free(b);
    printf("vf4-nx: coins: %s\n", how ? how : "as they were");
    int net = game_machine_network(GAME_NET_OFF);
    if (net < 0) {
        net_first = 1;
        printf("vf4-nx: network: off once the game makes its settings record\n");
    } else {
        printf("vf4-nx: network: %s\n", net ? "on" : "off");
    }

    machine_state = 1;
    if (quit_req) {                      /* quit while the machine was being set up */
        machine_state = 3;
        return;
    }
    frame_start = armGetSystemTick();
    int bad = game_machine_run();
    printf("vf4-nx: machine stopped%s: %s\n", bad ? " by itself" : "", game_machine_why());
    backup_save();
    machine_state = 3;
}

/*--- the main thread -------------------------------------------------------------*/

/* applet mode (album): not enough memory for the game; say so on the console */
static void applet_warning(void)
{
    consoleInit(NULL);
    printf("\n  VF4 Final Tuned NX\n\n"
           "  The game needs about 600 MB of memory and the applet mode gives far less.\n\n"
           "  Open it in title takeover: hold R while you start any game\n"
           "  and choose VF4 Final Tuned NX in the hbmenu.\n\n"
           "  Press + to go back.\n");
    consoleUpdate(NULL);
    while (appletMainLoop() && !nx_input_quit_asked()) {
        PadState p;
        padInitializeDefault(&p);
        padUpdate(&p);
        if (padGetButtonsDown(&p) & HidNpadButton_Plus)
            break;
        consoleUpdate(NULL);
    }
    consoleExit(NULL);
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    mkdir(DIR_ROOT, 0777);
    mkdir(USER_DIR, 0777);
    if (freopen(LOG_PATH, "w", stdout))
        setvbuf(stdout, NULL, _IOLBF, 0);
    if (freopen(LOG_PATH, "a", stderr))
        setvbuf(stderr, NULL, _IONBF, 0);
    printf("vf4-nx: start\n");

    nx_input_init();

    AppletType at = appletGetAppletType();
    if (at != AppletType_Application && at != AppletType_SystemApplication) {
        printf("vf4-nx: applet mode (%d): title takeover needed\n", (int)at);
        applet_warning();
        return 0;
    }

    Result rc = romfsInit();
    if (R_FAILED(rc)) {
        printf("vf4-nx: romfsInit failed: 0x%x\n", rc);
        return 1;
    }
    settings_read();
    if (set_shot && !set_cpu_picture)
        nx_gpu_shot(set_shot, 3, DIR_ROOT "/shot_gpu_%u.ppm");
    nx_menu_init(set_height, set_fps);
    printf("vf4-nx: the picture by the %s%s\n", set_cpu_picture ? "CPU (software)" : "GPU",
           set_cpu_picture ? "" : set_cpu_lights ? ", lights by the CPU" : ", lights by the GPU");
    if (nx_video_init(!set_cpu_picture)) {
        printf("vf4-nx: the screen could not start\n");
        romfsExit();
        return 1;
    }
    if (nx_audio_init())
        printf("vf4-nx: no sound (audren)\n");
    appletSetFocusHandlingMode(AppletFocusHandlingMode_NoSuspend);

    int thread_ok = 0;
    rc = threadCreate(&machine_thread, machine_main, NULL, NULL, MACHINE_STACK, 0x2C, 1);
    if (R_SUCCEEDED(rc)) {
        rc = threadStart(&machine_thread);
        if (R_SUCCEEDED(rc)) {
            thread_ok = 1;
            if (set_profile)
                nx_prof_start(machine_thread.handle, PROFILE_PATH);
        }
        else
            threadClose(&machine_thread);
    }
    if (!thread_ok) {
        printf("vf4-nx: the machine's thread could not start: 0x%x\n", rc);
        machine_state = 2;
    }

    while (appletMainLoop()) {
        if (nx_input_quit_asked()) {
            printf("vf4-nx: quit asked\n");
            break;
        }
        if (machine_state >= 2)
            break;
        if (nx_menu_take_save())
            settings_save();
        if (nx_video_present()) {
            printf("vf4-nx: no more pictures: the machine stops\n");
            break;
        }
    }

    quit_req = 1;
    if (machine_state == 1)
        game_machine_stop();
    if (thread_ok) {
        threadWaitForExit(&machine_thread);
        nx_prof_stop();
        threadClose(&machine_thread);
    }
    nx_audio_quit();
    nx_video_quit();
    romfsExit();
    printf("vf4-nx: bye\n");
    fflush(stdout);
    return 0;
}
