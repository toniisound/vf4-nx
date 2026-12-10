/* vf4-nx: the deko3d screen (see nx_video.h). */
#include "nx_video.h"

#include <arm_neon.h>
#include <deko3d.h>
#include <switch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nx_gpu.h"
#include "nx_menu.h"

#define FB_W 1280
#define FB_H 720
#define FB_NUM 2
#define PIC_W 640
#define PIC_H 480
#define CMD_SIZE (8u << 20)
#define OV_W 128                         /* the overlay's texture */
#define OV_H 24
#define OV_SCALE 2                       /* its texels on the screen */
#define MENU_LINES 7                     /* the quick menu's panel: lines of 5 x 7 glyphs, 10 texels a line */
#define MENU_W (NX_MENU_COLS * 6 + 12)
#define MENU_H (MENU_LINES * 10 + 8)
#define MENU_SCALE 2

static DkDevice dev;
static DkQueue queue;
static DkSwapchain swapchain;
static DkMemBlock fb_mem, cmd_mem, code_mem, tex_mem, staging_mem, desc_mem, ov_mem, ov_staging_mem, shot_mem,
    menu_mem, menu_staging_mem;
static DkImage fb[FB_NUM];
static DkImage tex, ov_tex, menu_tex;
static DkCmdBuf cmd;
static DkShader shaders[2];
static volatile int failed;              /* deko3d said an error, or the queue went into its error state */
static int failed_told;
static uint32_t fb_x, fb_w;              /* the 4:3 viewport */
static int use_gpu;
static unsigned gpu_serial = ~0u;

/* the software picture: the machine's thread copies its RGB here (a memcpy:
 * the conversion to RGBA is the main thread's, in present) */
static Mutex pic_lock;
static unsigned char pic[PIC_W * PIC_H * 3];
static int pic_new;
static char overlay[16];                 /* under pic_lock; "" none */
static char ov_shown[16];                /* what the overlay texture holds */
static unsigned char *staging, *ov_staging;
static unsigned shot_n, shot_count, shot_pending;
static char shot_fmt[96];

/* descriptors: images 0 the software picture, 1 the GPU's, 2 the overlay;
 * samplers 0 linear, 1 nearest */
#define D_SOFT 0
#define D_GPU 1
#define D_OV 2
#define D_MENU 3
#define D_COUNT 4

/* 5 x 7 glyphs, a row a byte, bit 4 the left column: digits, capitals (small letters as
 * capitals) and the signs the overlay and the quick menu use */
static const unsigned char *glyph(char c)
{
    static const unsigned char digits[10][7] = {
        { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E }, { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E },
        { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F }, { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E },
        { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 }, { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E },
        { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E }, { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 },
        { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E }, { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C },
    };
    static const unsigned char letters[26][7] = {
        { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 }, { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E }, /* A B */
        { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E }, { 0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C }, /* C D */
        { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F }, { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 }, /* E F */
        { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F }, { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 }, /* G H */
        { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E }, { 0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C }, /* I J */
        { 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 }, { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F }, /* K L */
        { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 }, { 0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11 }, /* M N */
        { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E }, { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 }, /* O P */
        { 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D }, { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 }, /* Q R */
        { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E }, { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 }, /* S T */
        { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E }, { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 }, /* U V */
        { 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A }, { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 }, /* W X */
        { 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04 }, { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F }, /* Y Z */
    };
    static const unsigned char dot[7] = { 0, 0, 0, 0, 0, 0x0C, 0x0C };
    static const unsigned char dash[7] = { 0, 0, 0, 0x1F, 0, 0, 0 };
    static const unsigned char colon[7] = { 0, 0x0C, 0x0C, 0, 0x0C, 0x0C, 0 };
    static const unsigned char comma[7] = { 0, 0, 0, 0, 0x0C, 0x04, 0x08 };
    static const unsigned char slash[7] = { 0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10 };
    static const unsigned char less[7] = { 0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02 };
    static const unsigned char more[7] = { 0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08 };
    static const unsigned char open[7] = { 0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02 };
    static const unsigned char close[7] = { 0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08 };
    static const unsigned char none[7];
    if (c >= '0' && c <= '9')
        return digits[c - '0'];
    if (c >= 'a' && c <= 'z')
        c = (char)(c - 'a' + 'A');
    if (c >= 'A' && c <= 'Z')
        return letters[c - 'A'];
    switch (c) {
    case '.': return dot;
    case '-': return dash;
    case ':': return colon;
    case ',': return comma;
    case '/': return slash;
    case '<': return less;
    case '>': return more;
    case '(': return open;
    case ')': return close;
    default: return none;
    }
}

/* RGB to RGBA (alpha 255), 16 pixels a step */
static void rgb_to_rgba(unsigned char *d, const unsigned char *s, int n)
{
    int i = 0;
    for (; i + 16 <= n; i += 16, s += 48, d += 64) {
        uint8x16x3_t v = vld3q_u8(s);
        uint8x16x4_t o = { { v.val[0], v.val[1], v.val[2], vdupq_n_u8(255) } };
        vst4q_u8(d, o);
    }
    for (; i < n; i++, s += 3, d += 4) {
        d[0] = s[0];
        d[1] = s[1];
        d[2] = s[2];
        d[3] = 255;
    }
}

/* the overlay texture's texels: the line in white on black, as wide as it is */
static int overlay_texels(unsigned char *d, const char *text)
{
    int n = (int)strlen(text);
    if (n > (OV_W - 2) / 6)
        n = (OV_W - 2) / 6;
    memset(d, 0, OV_W * OV_H * 4);
    for (int i = 0; i < OV_W * OV_H; i++)
        d[i * 4 + 3] = 255;
    for (int i = 0; i < n; i++) {
        const unsigned char *g = glyph(text[i]);
        for (int r = 0; r < 7; r++)
            for (int c = 0; c < 5; c++)
                if (g[r] & (0x10 >> c)) {
                    unsigned char *p = d + ((1 + r) * OV_W + 1 + i * 6 + c) * 4;
                    p[0] = p[1] = p[2] = 255;
                }
    }
    return n * 6 + 1;                    /* texels wide */
}

/* the quick menu's panel texels: lines of text on black, the selected one yellow, the first
 * (the title) white, the rest grey; 1 if it changed */
static unsigned char *menu_staging;
static int menu_texels(char lines[][NX_MENU_COLS + 1], int n, int selected)
{
    static char shown[MENU_LINES][NX_MENU_COLS + 1];
    static int shown_n = -1, shown_sel = -1;
    if (n == shown_n && selected == shown_sel && !memcmp(shown, lines, (size_t)n * sizeof shown[0]))
        return 0;
    memcpy(shown, lines, (size_t)n * sizeof shown[0]);
    shown_n = n;
    shown_sel = selected;
    unsigned char *d = menu_staging;
    for (int i = 0; i < MENU_W * MENU_H; i++) {
        d[i * 4] = d[i * 4 + 1] = d[i * 4 + 2] = 0;
        d[i * 4 + 3] = 255;
    }
    for (int l = 0; l < n; l++) {
        unsigned char col[3] = { 150, 150, 150 };
        if (l == 0)
            col[0] = col[1] = col[2] = 230;
        else if (l == selected)
            col[0] = 255, col[1] = 216, col[2] = 26;
        for (int i = 0; lines[l][i] && i < NX_MENU_COLS; i++) {
            const unsigned char *g = glyph(lines[l][i]);
            for (int r = 0; r < 7; r++)
                for (int c = 0; c < 5; c++)
                    if (g[r] & (0x10 >> c)) {
                        unsigned char *p = d + ((4 + l * 10 + r) * MENU_W + 6 + i * 6 + c) * 4;
                        p[0] = col[0];
                        p[1] = col[1];
                        p[2] = col[2];
                    }
        }
    }
    return 1;
}

/*--- the dynamic resolution (as doa2u-nx's): the GPU picture's height by the GPU's time a frame ---*/

static const unsigned dyn_steps[] = { 360, 432, 480, 504, 576, 648, 720 };   /* lowest first */
#define DYN_N (int)(sizeof dyn_steps / sizeof dyn_steps[0])
#define DYN_START 576u
#define DYN_WINDOW_MS 50.0               /* about three frames averaged */
#define DYN_DOWN_MS 12.0                 /* a window over this: down at once */
#define DYN_UP_MS 10.0                   /* up when the next height is predicted under this ... */
#define DYN_HOLD_S 2.0                   /* ... for this long */
#define DYN_SETTLE_S 0.1                 /* the timestamps lag a few frames behind a change */

static unsigned dyn_height = DYN_START;
static double dyn_busy, dyn_average;
static unsigned dyn_frames;
static u64 dyn_window, dyn_change, dyn_fits;
static int dyn_was;                      /* the last frame was dynamic */

static double secs(u64 ticks) { return (double)ticks / (double)armGetSystemTickFreq(); }

static void dyn_restart(void)
{
    u64 now = armGetSystemTick();
    dyn_busy = dyn_average = 0;
    dyn_frames = 0;
    dyn_window = dyn_change = dyn_fits = now;
}

/* once a frame that drew a scene, with its GPU milliseconds */
static void dyn_step(double busy_ms)
{
    dyn_busy += busy_ms;
    dyn_frames++;
    u64 now = armGetSystemTick();
    if (secs(now - dyn_window) * 1000.0 < DYN_WINDOW_MS)
        return;
    double busy = dyn_busy / dyn_frames;
    dyn_busy = 0;
    dyn_frames = 0;
    dyn_window = now;
    double since = secs(now - dyn_change);
    if (since < DYN_SETTLE_S)
        return;
    /* up slowly (smoothed), down at once */
    dyn_average = dyn_average > 0 && busy <= DYN_DOWN_MS ? dyn_average * 0.7 + busy * 0.3
                  : busy > dyn_average                   ? busy
                                                         : dyn_average;
    int step = 0;
    while (step + 1 < DYN_N && dyn_steps[step + 1] <= dyn_height)
        step++;
    double ratio, pred[DYN_N];
    for (int i = 0; i < DYN_N; i++) {
        ratio = (double)dyn_steps[i] / dyn_height;
        pred[i] = dyn_average * ratio * ratio;
    }
    int next = step;
    if (dyn_average > DYN_DOWN_MS && step > 0) {
        next = 0;
        for (int i = step - 1; i >= 0; i--)
            if (pred[i] <= DYN_UP_MS) {
                next = i;
                break;
            }
    } else if (step + 1 < DYN_N) {
        if (pred[step + 1] > DYN_UP_MS)
            dyn_fits = now;
        if (since >= DYN_HOLD_S && secs(now - dyn_fits) >= DYN_HOLD_S)
            next = step + 1;
    }
    if (next == step)
        return;
    printf("vf4-nx: dynamic resolution: %u -> %u lines (gpu %.2f ms a frame)\n", dyn_height, dyn_steps[next],
           dyn_average);
    dyn_average = pred[next];
    dyn_height = dyn_steps[next];
    dyn_change = dyn_fits = now;
}

/* the GPU picture's height for the next frame; in_use: the last one drawn (0: none yet) */
static unsigned height_now(unsigned in_use)
{
    unsigned h = nx_menu_height();
    if (h) {
        dyn_was = 0;
        return h;
    }
    if (!dyn_was) {                      /* into Dynamic: from the step at or under the height in use */
        dyn_was = 1;
        if (in_use) {
            unsigned u = in_use > NX_MENU_DYN_HIGH ? NX_MENU_DYN_HIGH : in_use;
            int i = 0;
            while (i + 1 < DYN_N && dyn_steps[i + 1] <= u)
                i++;
            dyn_height = dyn_steps[i];
        }
        dyn_restart();
    }
    return dyn_height;
}

static uint32_t align_up(uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); }

static int load_shader(DkShader *sh, const char *path, uint32_t *code_off)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("vf4-nx: no shader %s\n", path);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    void *dst = (char *)dkMemBlockGetCpuAddr(code_mem) + *code_off;
    if (fread(dst, 1, (size_t)n, f) != (size_t)n) {
        fclose(f);
        return -1;
    }
    fclose(f);
    DkShaderMaker m;
    dkShaderMakerDefaults(&m, code_mem, *code_off);
    dkShaderInitialize(sh, &m);
    *code_off = align_up(*code_off + (uint32_t)n, DK_SHADER_CODE_ALIGNMENT);
    return 0;
}

static DkMemBlock block(uint32_t size, uint32_t flags)
{
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, dev, align_up(size, DK_MEMBLOCK_ALIGNMENT));
    mm.flags = flags;
    return dkMemBlockCreate(&mm);
}

static DkMemBlock image(DkImage *img, uint32_t w, uint32_t h, uint32_t flags)
{
    DkImageLayoutMaker lm;
    dkImageLayoutMakerDefaults(&lm, dev);
    lm.flags = flags;
    lm.format = DkImageFormat_RGBA8_Unorm;
    lm.dimensions[0] = w;
    lm.dimensions[1] = h;
    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &lm);
    DkMemBlock m = block((uint32_t)dkImageLayoutGetSize(&layout), DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    dkImageInitialize(img, &layout, m, 0);
    return m;
}

static void image_descriptor(int slot, const DkImage *img)
{
    DkImageDescriptor *id = dkMemBlockGetCpuAddr(desc_mem);
    DkImageView v;
    dkImageViewDefaults(&v, img);
    dkImageDescriptorInitialize(&id[slot], &v, false, false);
}

/* deko3d's errors (and, with libdeko3dd, its warnings): into the log, not an abort */
static void dk_debug(void *user, const char *context, DkResult result, const char *message)
{
    (void)user;
    printf("vf4-nx: deko3d %s: result %d%s%s\n", context ? context : "?", (int)result, message ? ": " : "",
           message ? message : "");
    if (result != DkResult_Success)
        failed = 1;
}

/* once: what failed and what the GPU was drawing */
static void tell_failed(const char *where)
{
    if (failed_told)
        return;
    failed_told = 1;
    printf("vf4-nx: the GPU failed (%s); queue in its error state: %s\n", where,
           dkQueueIsInErrorState(queue) ? "yes" : "no");
    if (use_gpu)
        printf("vf4-nx: the last frame given to the GPU: %s\n", nx_gpu_last());
    fflush(stdout);
}

int nx_video_init(int gpu)
{
    mutexInit(&pic_lock);

    DkDeviceMaker dm;
    dkDeviceMakerDefaults(&dm);
    dm.cbDebug = dk_debug;
    dm.flags = DkDeviceFlags_DepthZeroToOne | DkDeviceFlags_OriginUpperLeft;
    dev = dkDeviceCreate(&dm);

    /* framebuffers and swapchain (no compression: a screen can be copied out, nx_video_shot) */
    DkImageLayoutMaker lm;
    dkImageLayoutMakerDefaults(&lm, dev);
    lm.flags = DkImageFlags_UsageRender | DkImageFlags_UsagePresent;
    lm.format = DkImageFormat_RGBA8_Unorm;
    lm.dimensions[0] = FB_W;
    lm.dimensions[1] = FB_H;
    DkImageLayout fb_layout;
    dkImageLayoutInitialize(&fb_layout, &lm);
    uint32_t fb_size = align_up((uint32_t)dkImageLayoutGetSize(&fb_layout), dkImageLayoutGetAlignment(&fb_layout));
    fb_mem = block(FB_NUM * fb_size, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    DkImage const *fbs[FB_NUM];
    for (int i = 0; i < FB_NUM; i++) {
        dkImageInitialize(&fb[i], &fb_layout, fb_mem, i * fb_size);
        fbs[i] = &fb[i];
    }
    DkSwapchainMaker sm;
    dkSwapchainMakerDefaults(&sm, dev, nwindowGetDefault(), fbs, FB_NUM);
    swapchain = dkSwapchainCreate(&sm);

    DkQueueMaker qm;
    dkQueueMakerDefaults(&qm, dev);
    qm.flags = DkQueueFlags_Graphics;
    queue = dkQueueCreate(&qm);

    cmd_mem = block(CMD_SIZE, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    DkCmdBufMaker cm;
    dkCmdBufMakerDefaults(&cm, dev);
    cmd = dkCmdBufCreate(&cm);

    code_mem = block(0x10000, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code);
    uint32_t off = 0;
    if (load_shader(&shaders[0], "romfs:/shaders/blit_vsh.dksh", &off) ||
        load_shader(&shaders[1], "romfs:/shaders/blit_fsh.dksh", &off))
        return -1;

    /* the software picture's texture and its staging buffer; the overlay's */
    tex_mem = image(&tex, PIC_W, PIC_H, 0);
    staging_mem = block(PIC_W * PIC_H * 4, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached);
    staging = dkMemBlockGetCpuAddr(staging_mem);
    memset(staging, 0, PIC_W * PIC_H * 4);
    ov_mem = image(&ov_tex, OV_W, OV_H, 0);
    ov_staging_mem = block(OV_W * OV_H * 4, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached);
    ov_staging = dkMemBlockGetCpuAddr(ov_staging_mem);
    menu_mem = image(&menu_tex, MENU_W, MENU_H, 0);
    menu_staging_mem = block(MENU_W * MENU_H * 4, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached);
    menu_staging = dkMemBlockGetCpuAddr(menu_staging_mem);

    desc_mem = block(DK_MEMBLOCK_ALIGNMENT, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    image_descriptor(D_SOFT, &tex);
    image_descriptor(D_GPU, &tex);
    image_descriptor(D_OV, &ov_tex);
    image_descriptor(D_MENU, &menu_tex);
    DkSamplerDescriptor *sdesc = (DkSamplerDescriptor *)((char *)dkMemBlockGetCpuAddr(desc_mem) + 256);
    DkSampler s;
    dkSamplerDefaults(&s);
    s.minFilter = DkFilter_Linear;
    s.magFilter = DkFilter_Linear;
    s.wrapMode[0] = s.wrapMode[1] = s.wrapMode[2] = DkWrapMode_ClampToEdge;
    dkSamplerDescriptorInitialize(&sdesc[0], &s);
    s.minFilter = DkFilter_Nearest;
    s.magFilter = DkFilter_Nearest;
    dkSamplerDescriptorInitialize(&sdesc[1], &s);

    pic_new = 1;                         /* the first present uploads the black staging over the texture */
    fb_w = FB_H * 4 / 3;                 /* 960 */
    fb_x = (FB_W - fb_w) / 2;
    use_gpu = gpu;
    if (gpu && nx_gpu_init(dev, queue)) {
        printf("vf4-nx: the GPU renderer could not start\n");
        return -1;
    }
    return 0;
}

void nx_video_picture(const unsigned char *rgb, int w, int h)
{
    if (w != PIC_W || h != PIC_H)       /* the 4:3 picture only */
        return;
    mutexLock(&pic_lock);
    memcpy(pic, rgb, sizeof pic);
    pic_new = 1;
    mutexUnlock(&pic_lock);
}

void nx_video_overlay(const char *text)
{
    mutexLock(&pic_lock);
    if (text) {
        strncpy(overlay, text, sizeof overlay - 1);
        overlay[sizeof overlay - 1] = 0;
    } else {
        overlay[0] = 0;
    }
    mutexUnlock(&pic_lock);
}

void nx_video_shot(unsigned n, const char *path_fmt)
{
    mutexLock(&pic_lock);
    snprintf(shot_fmt, sizeof shot_fmt, "%s", path_fmt);
    shot_n = n;
    mutexUnlock(&pic_lock);
}

/* a screen copied out by the last present into its file */
static void shot_write(void)
{
    if (!shot_pending)
        return;
    shot_pending = 0;
    char path[128];
    snprintf(path, sizeof path, shot_fmt, shot_count++);
    FILE *f = fopen(path, "wb");
    if (!f)
        return;
    fprintf(f, "P6\n%u %u\n255\n", FB_W, FB_H);
    const unsigned char *s = dkMemBlockGetCpuAddr(shot_mem);
    static unsigned char row[FB_W * 3];
    for (int y = 0; y < FB_H; y++, s += FB_W * 4) {
        for (int x = 0; x < FB_W; x++) {
            row[x * 3] = s[x * 4];
            row[x * 3 + 1] = s[x * 4 + 1];
            row[x * 3 + 2] = s[x * 4 + 2];
        }
        fwrite(row, 1, sizeof row, f);
    }
    fclose(f);
    printf("vf4-nx: screen saved (%s)\n", path);
}

int nx_video_present(void)
{
    if (failed) {
        tell_failed("before the frame");
        return -1;
    }
    dkQueueWaitIdle(queue);              /* the command memory, the staging and the GPU's buffers are free */
    if (failed || dkQueueIsInErrorState(queue)) {
        failed = 1;
        tell_failed("the frame before");
        return -1;
    }
    static unsigned gpu_h;               /* the height of the GPU picture last drawn */
    double busy_ms = -1;
    if (use_gpu) {
        nx_gpu_after();
        if (nx_gpu_busy(&busy_ms) && !nx_menu_height())
            dyn_step(busy_ms);
    }
    shot_write();
    dkCmdBufClear(cmd);
    dkCmdBufAddMemory(cmd, cmd_mem, 0, CMD_SIZE);

    /* the picture: the GPU renderer's, or the software one into its texture */
    const DkImage *src = &tex;
    int src_slot = D_SOFT, upload = 0, desc_changed = 0;
    if (use_gpu) {
        unsigned w, h, serial, frame;
        const DkImage *g = nx_gpu_draw(cmd, height_now(gpu_h), &w, &h, &serial, &frame);
        if (g) {
            gpu_h = h;
            if (serial != gpu_serial) {
                image_descriptor(D_GPU, g);
                gpu_serial = serial;
                desc_changed = 1;
            }
            src = g;
            src_slot = D_GPU;
        }
    }
    char text[sizeof overlay];
    mutexLock(&pic_lock);
    if (!use_gpu && pic_new) {
        rgb_to_rgba(staging, pic, PIC_W * PIC_H);
        pic_new = 0;
        upload = 1;
    }
    memcpy(text, overlay, sizeof text);
    unsigned want_shot = shot_n;
    if (shot_n)
        shot_n--;
    mutexUnlock(&pic_lock);
    (void)src;

    if (upload) {
        dkMemBlockFlushCpuCache(staging_mem, 0, PIC_W * PIC_H * 4);
        DkCopyBuf cb = { dkMemBlockGetGpuAddr(staging_mem), 0, 0 };
        DkImageView dv;
        dkImageViewDefaults(&dv, &tex);
        DkImageRect r = { 0, 0, 0, PIC_W, PIC_H, 1 };
        dkCmdBufCopyBufferToImage(cmd, &cb, &dv, &r, 0);
    }
    static int ov_w;
    if (strcmp(text, ov_shown)) {
        memcpy(ov_shown, text, sizeof ov_shown);
        ov_w = text[0] ? overlay_texels(ov_staging, text) : 0;
        if (ov_w) {
            dkMemBlockFlushCpuCache(ov_staging_mem, 0, OV_W * OV_H * 4);
            DkCopyBuf cb = { dkMemBlockGetGpuAddr(ov_staging_mem), 0, 0 };
            DkImageView dv;
            dkImageViewDefaults(&dv, &ov_tex);
            DkImageRect r = { 0, 0, 0, OV_W, OV_H, 1 };
            dkCmdBufCopyBufferToImage(cmd, &cb, &dv, &r, 0);
        }
    }
    int menu_open = nx_menu_is_open();
    if (menu_open) {
        static char lines[MENU_LINES][NX_MENU_COLS + 1];
        int sel = -1;
        memset(lines, 0, sizeof lines);
        int n = nx_menu_lines(lines, MENU_LINES, &sel, use_gpu ? gpu_h : PIC_H, use_gpu ? busy_ms : -1);
        if (menu_texels(lines, n, sel)) {
            dkMemBlockFlushCpuCache(menu_staging_mem, 0, MENU_W * MENU_H * 4);
            DkCopyBuf cb = { dkMemBlockGetGpuAddr(menu_staging_mem), 0, 0 };
            DkImageView dv;
            dkImageViewDefaults(&dv, &menu_tex);
            DkImageRect r = { 0, 0, 0, MENU_W, MENU_H, 1 };
            dkCmdBufCopyBufferToImage(cmd, &cb, &dv, &r, 0);
        }
    }
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image | (desc_changed ? DkInvalidateFlags_Descriptors : 0));

    int slot = dkQueueAcquireImage(queue, swapchain);
    if (failed || slot < 0 || slot >= FB_NUM) {
        failed = 1;
        tell_failed("taking a screen");
        return -1;
    }
    DkImageView cv;
    dkImageViewDefaults(&cv, &fb[slot]);
    dkCmdBufBindRenderTarget(cmd, &cv, NULL);
    dkCmdBufSetScissors(cmd, 0, &(DkScissor){ 0, 0, FB_W, FB_H }, 1);
    DkColorWriteState cws;
    dkColorWriteStateDefaults(&cws);
    dkCmdBufBindColorWriteState(cmd, &cws);
    dkCmdBufClearColorFloat(cmd, 0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 1.0f);
    dkCmdBufSetViewports(cmd, 0, &(DkViewport){ (float)fb_x, 0.0f, (float)fb_w, (float)FB_H, 0.0f, 1.0f }, 1);

    DkShader const *sh[2] = { &shaders[0], &shaders[1] };
    dkCmdBufBindShaders(cmd, DkStageFlag_GraphicsMask, sh, 2);
    dkCmdBufBindVtxAttribState(cmd, NULL, 0);
    dkCmdBufBindVtxBufferState(cmd, NULL, 0);
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    DkColorState cs;
    dkColorStateDefaults(&cs);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = 0;
    ds.depthWriteEnable = 0;
    ds.stencilTestEnable = 0;
    dkCmdBufBindRasterizerState(cmd, &rs);
    dkCmdBufBindColorState(cmd, &cs);
    dkCmdBufBindDepthStencilState(cmd, &ds);
    DkGpuAddr d = dkMemBlockGetGpuAddr(desc_mem);
    dkCmdBufBindImageDescriptorSet(cmd, d, D_COUNT);
    dkCmdBufBindSamplerDescriptorSet(cmd, d + 256, 2);
    dkCmdBufBindTexture(cmd, DkStage_Fragment, 0, dkMakeTextureHandle(src_slot, 0));
    dkCmdBufDraw(cmd, DkPrimitive_Triangles, 3, 1, 0, 0);

    if (ov_w) {                          /* the overlay: its line's texels, OV_SCALE to a screen pixel */
        float s = (float)fb_w / PIC_W;  /* 1.5: the overlay's corner 8 picture pixels in */
        float x = fb_x + 8 * s, y = 8 * s;
        dkCmdBufSetViewports(cmd, 0, &(DkViewport){ x, y, (float)(OV_W * OV_SCALE), (float)(OV_H * OV_SCALE), 0.0f, 1.0f }, 1);
        dkCmdBufSetScissors(cmd, 0, &(DkScissor){ (uint32_t)x, (uint32_t)y, (uint32_t)(ov_w * OV_SCALE), 9 * OV_SCALE }, 1);
        dkCmdBufBindTexture(cmd, DkStage_Fragment, 0, dkMakeTextureHandle(D_OV, 1));
        dkCmdBufDraw(cmd, DkPrimitive_Triangles, 3, 1, 0, 0);
    }

    if (menu_open) {                     /* the quick menu's panel, in the middle of the screen */
        float x = (FB_W - MENU_W * MENU_SCALE) / 2, y = (FB_H - MENU_H * MENU_SCALE) / 2;
        dkCmdBufSetViewports(cmd, 0, &(DkViewport){ x, y, (float)(MENU_W * MENU_SCALE), (float)(MENU_H * MENU_SCALE), 0.0f, 1.0f }, 1);
        dkCmdBufSetScissors(cmd, 0, &(DkScissor){ (uint32_t)x, (uint32_t)y, MENU_W * MENU_SCALE, MENU_H * MENU_SCALE }, 1);
        dkCmdBufBindTexture(cmd, DkStage_Fragment, 0, dkMakeTextureHandle(D_MENU, 1));
        dkCmdBufDraw(cmd, DkPrimitive_Triangles, 3, 1, 0, 0);
    }

    if (want_shot) {
        if (!shot_mem)
            shot_mem = block(FB_W * FB_H * 4, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
        dkCmdBufBarrier(cmd, DkBarrier_Fragments, 0);
        DkImageRect r = { 0, 0, 0, FB_W, FB_H, 1 };
        DkCopyBuf cb = { dkMemBlockGetGpuAddr(shot_mem), 0, 0 };
        dkCmdBufCopyImageToBuffer(cmd, &cv, &r, &cb, 0);
        shot_pending = 1;
    }

    dkQueueSubmitCommands(queue, dkCmdBufFinishList(cmd));
    dkQueuePresentImage(queue, swapchain, slot);
    return failed ? -1 : 0;
}

void nx_video_quit(void)
{
    if (!failed)
        dkQueueWaitIdle(queue);
    if (use_gpu)
        nx_gpu_quit();
    dkQueueDestroy(queue);
    dkCmdBufDestroy(cmd);
    dkSwapchainDestroy(swapchain);
    DkMemBlock m[] = { menu_staging_mem, menu_mem, shot_mem, desc_mem, ov_staging_mem, ov_mem, staging_mem, tex_mem, code_mem, cmd_mem, fb_mem };
    for (unsigned i = 0; i < sizeof m / sizeof m[0]; i++)
        if (m[i])
            dkMemBlockDestroy(m[i]);
    dkDeviceDestroy(dev);
}
