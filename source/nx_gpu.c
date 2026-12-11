/* vf4-nx: the GPU renderer (nx_gpu.h): upstream's runtime/host/gpu_render.c
 * (SDL_GPU) on deko3d, the same steps:
 *
 *   1. the background plane over the whole target (depth cleared to 0, the
 *      far end: z is 1/w and larger is nearer);
 *   2. the opaque and punch-through lists in their order, each batch with
 *      the depth compare of its polygons; they write stencil bit 0 when
 *      their polygons take shadows, bit 3 for the 3D scene;
 *   3. the opaque list's modifier volumes, one at a time: the triangles
 *      invert stencil bit 1 where they lie in front of what is drawn, a
 *      rectangle over the volume moves that into bit 2 and clears bit 1;
 *      then every pixel with bits 0 and 2 is multiplied by the shadow scale;
 *   4. the translucent list from the back, blended.
 *
 * A pass into a texture (a stage's reflection in its water, design.md
 * section 78) comes before the frame that uses it and is drawn first, the
 * same way at one pixel a pixel, into a target picture of its own; the
 * frame's states that name it take their texels from it.
 *
 * Where SDL_GPU has pipelines, deko3d has state set as the commands go;
 * where it has transfer buffers, the CPU writes into GPU memory (cached,
 * then flushed): nx_video_present waits for the queue to be idle before it
 * asks for the next frame, so nothing is in use when it is written. */
#include "nx_gpu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "view.h"

#define ARENA_BYTES (VIEW_GPU_ARENA * 4u)
#define CODE_SIZE 0x40000

static uint32_t align_up(uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); }

/*---- what the machine's thread hands over (as gpu_render.c) -------------------*/

typedef struct held {
    view_gpu_frame f;
    view_gpu_vertex *v;
    size_t v_cap;
    view_gpu_state *st;
    size_t st_cap;
    view_gpu_draw *d;
    size_t d_cap;
    float *vol;
    size_t vol_cap;
    view_gpu_volume *vols;
    size_t vols_cap;
    float *lit, *lights;
    size_t lit_cap, lights_cap;
} held;

typedef struct packet {
    held h;
    size_t up_end;                       /* the texel uploads up to here are this frame's and those before it */
    held *pass;                          /* its passes into textures, in their order */
    int npass;
} packet;

static Mutex lock;
static packet pk[4];
static held pk_pass[4][VIEW_GPU_TARGETS];
static held pend[VIEW_GPU_TARGETS];
static int npend;
static int pk_wait[2], pk_nwait, pk_reading = -1;
static unsigned stat_submitted, stat_replaced, stat_drawn;
static u32 *up;                          /* texel uploads waiting: [at, n, n texels] */
static size_t up_n, up_cap;
static int up_all = 1;                   /* the next frame sends all the arena in use */

static int grow(void **p, size_t *cap, size_t need, size_t elem)
{
    if (need <= *cap)
        return 0;
    size_t c = *cap ? *cap : 1024;
    while (c < need)
        c *= 2;
    void *n = realloc(*p, c * elem);
    if (!n)
        return -1;
    *p = n;
    *cap = c;
    return 0;
}
#define GROW(p, cap, need) grow((void **)&(p), &(cap), (need), sizeof *(p))

/* f into memory of its own (the lock is held) */
static int hold(held *h, const view_gpu_frame *f)
{
    if (GROW(h->v, h->v_cap, f->nv) || GROW(h->st, h->st_cap, f->nst) || GROW(h->d, h->d_cap, f->ndraws) ||
        GROW(h->vol, h->vol_cap, (size_t)f->nvol_xyz * 3) || GROW(h->vols, h->vols_cap, f->nvols) ||
        GROW(h->lit, h->lit_cap, (size_t)f->nlit + 1) || GROW(h->lights, h->lights_cap, (size_t)f->nlights + 1))
        return -1;
    h->f = *f;
    memcpy(h->v, f->v, (size_t)f->nv * sizeof *h->v);
    memcpy(h->st, f->st, (size_t)f->nst * sizeof *h->st);
    memcpy(h->d, f->draws, (size_t)f->ndraws * sizeof *h->d);
    memcpy(h->vol, f->vol_xyz, (size_t)f->nvol_xyz * 3 * sizeof(float));
    memcpy(h->vols, f->vols, (size_t)f->nvols * sizeof *h->vols);
    if (f->nlit)
        memcpy(h->lit, f->lit, (size_t)f->nlit * sizeof(float));
    if (f->nlights)
        memcpy(h->lights, f->lights, (size_t)f->nlights * sizeof(float));
    h->f.v = h->v;
    h->f.st = h->st;
    h->f.draws = h->d;
    h->f.vol_xyz = h->vol;
    h->f.vols = h->vols;
    h->f.lit = h->lit;
    h->f.lights = h->lights;
    h->f.rt_tris = NULL;                 /* what the ray tracing and the motion vectors would take: not used here */
    h->f.rt_jobs = NULL;
    h->f.rt_verts = NULL;
    h->f.rt_xf = NULL;
    h->f.nrt_verts = h->f.nrt_xf = 0;
    h->f.mv = NULL;
    h->f.nmv = 0;
    h->f.rt_strips = NULL;
    h->f.nrt_tris = h->f.nrt_strips = 0;
    h->f.dirty = NULL;
    h->f.ndirty = 0;
    h->f.arena = NULL;
    return 0;
}

void nx_gpu_submit(const view_gpu_frame *f)
{
    mutexLock(&lock);
    if (up_all && !GROW(up, up_cap, (size_t)f->arena_texels + 2)) {
        up_n = 0;
        if (f->arena_texels) {
            up[up_n++] = 0;
            up[up_n++] = f->arena_texels;
            memcpy(up + up_n, f->arena, (size_t)f->arena_texels * 4);
            up_n += f->arena_texels;
        }
        up_all = 0;
    }
    for (u32 i = 0; i < f->ndirty; i++) {
        u32 at = f->dirty[i].at, n = f->dirty[i].n;
        if (GROW(up, up_cap, up_n + 2 + n))
            break;
        up[up_n++] = at;
        up[up_n++] = n;
        memcpy(up + up_n, f->arena + at, (size_t)n * 4);
        up_n += n;
    }
    if (f->target) {
        int k = 0;
        while (k < npend && pend[k].f.target != f->target)
            k++;
        if (k < npend) {
            held old = pend[k];
            for (int i = k; i + 1 < npend; i++)
                pend[i] = pend[i + 1];
            pend[--npend] = old;
        }
        if (npend < VIEW_GPU_TARGETS && !hold(&pend[npend], f))
            npend++;
        mutexUnlock(&lock);
        return;
    }
    stat_submitted++;
    int w = 0;
    while (w == pk_reading || (pk_nwait > 0 && w == pk_wait[0]) || (pk_nwait > 1 && w == pk_wait[1]))
        w++;
    packet *p = &pk[w];
    if (hold(&p->h, f)) {
        mutexUnlock(&lock);
        return;
    }
    p->up_end = up_n;
    p->pass = pk_pass[w];
    for (int i = 0; i < npend; i++) {
        held t = p->pass[i];
        p->pass[i] = pend[i];
        pend[i] = t;
    }
    p->npass = npend;
    npend = 0;
    if (pk_nwait == 2) {
        stat_replaced++;
        pk_wait[0] = pk_wait[1];
        pk_nwait = 1;
    }
    pk_wait[pk_nwait++] = w;
    mutexUnlock(&lock);
}

void nx_gpu_stats(unsigned *drawn, unsigned *submitted, unsigned *replaced)
{
    mutexLock(&lock);
    *drawn = stat_drawn;
    *submitted = stat_submitted;
    *replaced = stat_replaced;
    mutexUnlock(&lock);
}

/*---- the GPU's side -------------------------------------------------------------*/

typedef struct gbuf {
    DkMemBlock mb;
    u8 *cpu;
    DkGpuAddr gpu;
    u32 size;
} gbuf;

typedef struct gimg {
    DkMemBlock mb;
    DkImage img;
    u32 w, h;
} gimg;

static DkDevice dev;
static DkQueue queue;
static DkMemBlock code_mem;
static DkShader sh_scene_v, sh_scene_f, sh_vol_v, sh_rect_v, sh_bg_f, sh_const_f;
static gbuf arena;                       /* the texels (view.c's arena) */
static gbuf fd;                          /* a frame's vertices, states, volumes, lights, uniforms */
static u32 fd_top;
static gbuf desc;                        /* image descriptors 0..3 the target pictures, 4 none; sampler 0 */
static gbuf shot_buf;
static gbuf ts;                          /* two GPU timestamps around a frame's scene (16 bytes each) */
static int ts_pending, busy_new;
static double busy_ms = -1;
static gimg t_color, t_ds, t_none;
static gimg t_pass[VIEW_GPU_TARGETS], t_pass_ds[VIEW_GPU_TARGETS];
static unsigned pic_serial, last_frame;
static int have_picture, desc_dirty = 1;
static unsigned shot_first, shot_n;
static char shot_fmt[96];
static int shot_pending;
static unsigned shot_frame, shot_w, shot_h;
static volatile int check_on;
static int check_lines;
static char last_desc[512] = "none";

/* gpustage=1: the parts of a scene switched on one after another, STAGE_FRAMES frames each, to
 * find on the console which one the GPU fails at (the log says each stage as it starts) */
#define F_BG 1                           /* the background plane */
#define F_GEOM 2                         /* the opaque and punch-through lists, one colour */
#define F_FRAG 4                         /* ... with their fragment shader, untextured */
#define F_TEX 8                          /* ... textured */
#define F_SHADOW 16                      /* the modifier volumes and the shadow */
#define F_TRANS 32                       /* the translucent list (as the others until F_BLEND) */
#define F_BLEND 64                       /* the translucent list blended */
#define F_ALL 127
#define STAGE_FRAMES 60
#define F_BASE (F_BG | F_SHADOW | F_GEOM | F_TRANS)
static const struct { unsigned feat; const char *what; } stage_tab[] = {
    { F_BG | F_SHADOW, "background, shadows" },
    { F_BASE, "+ the scene's triangles, one colour" },
    { F_BASE | F_FRAG, "+ the scene's fragment shader, untextured" },
    { F_BASE | F_FRAG | F_TEX, "+ textures" },
    { F_ALL, "+ blending (everything)" },
};
static volatile int stage_on;
static unsigned feat = F_ALL;
static int stage_now = -1;

#define IMG_NONE 4
#define DESC_IMAGES 5

static int gbuf_make(gbuf *b, u32 size, u32 flags)
{
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, dev, align_up(size, DK_MEMBLOCK_ALIGNMENT));
    mm.flags = flags;
    b->mb = dkMemBlockCreate(&mm);
    if (!b->mb)
        return -1;
    b->cpu = dkMemBlockGetCpuAddr(b->mb);
    b->gpu = dkMemBlockGetGpuAddr(b->mb);
    b->size = align_up(size, DK_MEMBLOCK_ALIGNMENT);
    return 0;
}

static void gbuf_free(gbuf *b)
{
    if (b->mb)
        dkMemBlockDestroy(b->mb);
    memset(b, 0, sizeof *b);
}

static void gimg_free(gimg *g)
{
    if (g->mb)
        dkMemBlockDestroy(g->mb);
    memset(g, 0, sizeof *g);
}

static int gimg_make(gimg *g, u32 w, u32 h, DkImageFormat fmt, u32 flags)
{
    gimg_free(g);
    DkImageLayoutMaker lm;
    dkImageLayoutMakerDefaults(&lm, dev);
    lm.flags = flags;
    lm.format = fmt;
    lm.dimensions[0] = w;
    lm.dimensions[1] = h;
    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &lm);
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, dev, align_up((uint32_t)dkImageLayoutGetSize(&layout), DK_MEMBLOCK_ALIGNMENT));
    mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    g->mb = dkMemBlockCreate(&mm);
    if (!g->mb)
        return -1;
    dkImageInitialize(&g->img, &layout, g->mb, 0);
    g->w = w;
    g->h = h;
    return 0;
}

static int load_shader(DkShader *sh, const char *path, uint32_t *off)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("vf4-nx: no shader %s\n", path);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    if (*off + (uint32_t)n > CODE_SIZE) {
        fclose(f);
        return -1;
    }
    void *dst = (char *)dkMemBlockGetCpuAddr(code_mem) + *off;
    size_t got = fread(dst, 1, (size_t)n, f);
    fclose(f);
    if (got != (size_t)n)
        return -1;
    DkShaderMaker m;
    dkShaderMakerDefaults(&m, code_mem, *off);
    dkShaderInitialize(sh, &m);
    *off = align_up(*off + (uint32_t)n, DK_SHADER_CODE_ALIGNMENT);
    return 0;
}

int nx_gpu_init(DkDevice d, DkQueue q)
{
    dev = d;
    queue = q;
    mutexInit(&lock);
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, dev, CODE_SIZE);
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
    code_mem = dkMemBlockCreate(&mm);
    uint32_t off = 0;
    if (!code_mem || load_shader(&sh_scene_v, "romfs:/shaders/scene_vsh.dksh", &off) ||
        load_shader(&sh_scene_f, "romfs:/shaders/scene_fsh.dksh", &off) ||
        load_shader(&sh_vol_v, "romfs:/shaders/volume_vsh.dksh", &off) ||
        load_shader(&sh_rect_v, "romfs:/shaders/rect_vsh.dksh", &off) ||
        load_shader(&sh_bg_f, "romfs:/shaders/background_fsh.dksh", &off) ||
        load_shader(&sh_const_f, "romfs:/shaders/constant_fsh.dksh", &off))
        return -1;
    if (gbuf_make(&arena, ARENA_BYTES, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached) ||
        gbuf_make(&fd, 8u << 20, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached) ||
        gbuf_make(&desc, DK_MEMBLOCK_ALIGNMENT, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached) ||
        gbuf_make(&ts, DK_MEMBLOCK_ALIGNMENT, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached))
        return -1;
    if (gimg_make(&t_none, 1, 1, DkImageFormat_RGBA8_Unorm, 0))
        return -1;
    DkSamplerDescriptor *sd = (DkSamplerDescriptor *)(desc.cpu + 256);
    DkSampler s;
    dkSamplerDefaults(&s);
    s.minFilter = DkFilter_Nearest;
    s.magFilter = DkFilter_Nearest;
    s.wrapMode[0] = s.wrapMode[1] = s.wrapMode[2] = DkWrapMode_ClampToEdge;
    dkSamplerDescriptorInitialize(&sd[0], &s);
    view_host_gpu_passes(1);
    printf("vf4-nx: GPU renderer ready (arena %u MiB)\n", ARENA_BYTES >> 20);
    return 0;
}

/* the image descriptors: the target pictures (none where there is none) */
static void desc_write(void)
{
    DkImageDescriptor *id = (DkImageDescriptor *)desc.cpu;
    for (int k = 0; k <= VIEW_GPU_TARGETS; k++) {
        const gimg *g = k < VIEW_GPU_TARGETS && t_pass[k].mb ? &t_pass[k] : &t_none;
        DkImageView v;
        dkImageViewDefaults(&v, &g->img);
        dkImageDescriptorInitialize(&id[k], &v, false, false);
    }
    desc_dirty = 0;
}

/* a frame's data: n bytes into fd, 256-aligned; its GPU address */
static DkGpuAddr fd_put(const void *src, u32 n)
{
    u32 at = fd_top;
    if (n && src)
        memcpy(fd.cpu + at, src, n);
    fd_top = align_up(at + (n ? n : 16), DK_UNIFORM_BUF_ALIGNMENT);
    return fd.gpu + at;
}

static u32 held_bytes(const view_gpu_frame *f)
{
    return f->nv * (u32)sizeof(view_gpu_vertex) + f->nst * (u32)sizeof(view_gpu_state) +
           f->nvol_xyz * 3u * (u32)sizeof(float) + (f->nlit + f->nlights) * (u32)sizeof(float) + 6 * 256;
}

/*---- render state ----------------------------------------------------------------*/

static DkBlendFactor blend_of(u32 f, int src)
{
    switch (f) {
    case 0: return DkBlendFactor_Zero;
    case 1: return DkBlendFactor_One;
    case 2: return src ? DkBlendFactor_DstColor : DkBlendFactor_SrcColor;
    case 3: return src ? DkBlendFactor_InvDstColor : DkBlendFactor_InvSrcColor;
    case 4: return DkBlendFactor_SrcAlpha;
    case 5: return DkBlendFactor_InvSrcAlpha;
    case 6: return DkBlendFactor_One;
    default: return DkBlendFactor_Zero;
    }
}

static DkCompareOp compare_of(u32 depth)
{
    static const DkCompareOp ops[8] = {
        DkCompareOp_Never, DkCompareOp_Less, DkCompareOp_Equal, DkCompareOp_Lequal,
        DkCompareOp_Greater, DkCompareOp_NotEqual, DkCompareOp_Gequal, DkCompareOp_Always,
    };
    return ops[depth & 7];
}

static void set_depth(DkCmdBuf cmd, int test, int write, DkCompareOp op, int stencil, DkCompareOp sop, DkStencilOp pass,
                      DkStencilOp dfail)
{
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = test;
    ds.depthWriteEnable = test && write;
    ds.depthCompareOp = test ? op : DkCompareOp_Always;
    ds.stencilTestEnable = stencil;
    ds.stencilFrontFailOp = ds.stencilBackFailOp = DkStencilOp_Keep;
    ds.stencilFrontPassOp = ds.stencilBackPassOp = pass;
    ds.stencilFrontDepthFailOp = ds.stencilBackDepthFailOp = dfail;
    ds.stencilFrontCompareOp = ds.stencilBackCompareOp = sop;
    dkCmdBufBindDepthStencilState(cmd, &ds);
}

/* alpha_test: the punch-through list's (scene_fsh's output alpha is its own test's answer, 0 or 1,
 * against the reference 0.5, dkCmdBufSetAlphaRef) */
static void set_color(DkCmdBuf cmd, int blend, DkBlendFactor src, DkBlendFactor dst, int write, int alpha_test)
{
    DkColorState cs;
    dkColorStateDefaults(&cs);
    cs.blendEnableMask = blend ? 1 : 0;
    cs.alphaCompareOp = alpha_test ? DkCompareOp_Gequal : DkCompareOp_Always;
    dkCmdBufBindColorState(cmd, &cs);
    if (blend) {
        DkBlendState bs;
        dkBlendStateDefaults(&bs);
        bs.colorBlendOp = bs.alphaBlendOp = DkBlendOp_Add;
        bs.srcColorBlendFactor = bs.srcAlphaBlendFactor = src;
        bs.dstColorBlendFactor = bs.dstAlphaBlendFactor = dst;
        dkCmdBufBindBlendState(cmd, 0, &bs);
    }
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    if (!write)
        cw.masks = 0;
    dkCmdBufBindColorWriteState(cmd, &cw);
}

static void bind_shaders(DkCmdBuf cmd, const DkShader *v, const DkShader *f)
{
    DkShader const *sh[2] = { v, f };
    dkCmdBufBindShaders(cmd, DkStageFlag_GraphicsMask, sh, 2);
}

/* the uniform blocks of a scene, in fd; pushed as the commands go */
typedef struct ubos {
    DkGpuAddr vu, rect, fu, bg, cst;
} ubos;

typedef struct { float rect[4], screen[4]; } rect_u;
typedef struct { float p0[4]; u32 p1[4]; u32 fog[132]; } scene_fu;

static void rect_draw(DkCmdBuf cmd, const ubos *u, float x0, float y0, float x1, float y1, const view_gpu_frame *f)
{
    rect_u r = { { x0, y0, x1, y1 }, { (float)f->w, (float)f->h, 0, 0 } };
    dkCmdBufPushConstants(cmd, u->rect, align_up(sizeof r, DK_UNIFORM_BUF_ALIGNMENT), 0, sizeof r, &r);
    dkCmdBufDraw(cmd, DkPrimitive_Triangles, 6, 1, 0, 0);
}

static void rect_shaders(DkCmdBuf cmd, const ubos *u, const DkShader *frag)
{
    bind_shaders(cmd, &sh_rect_v, frag);
    dkCmdBufBindVtxAttribState(cmd, NULL, 0);
    dkCmdBufBindVtxBufferState(cmd, NULL, 0);
    dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, 0, u->rect, 256);
    if (frag == &sh_bg_f)
        dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, 0, u->bg, 256);
    else
        dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, 0, u->cst, 256);
}

/* the addresses of one scene's buffers in fd */
typedef struct scene_at {
    DkGpuAddr v, st, vol, lit, lights;
    u32 vb, sb, volb, litb, lsb;
} scene_at;

static void scene_upload(scene_at *a, const view_gpu_frame *f, view_gpu_state **states)
{
    a->vb = f->nv * (u32)sizeof(view_gpu_vertex);
    a->sb = f->nst * (u32)sizeof(view_gpu_state);
    a->volb = f->nvol_xyz * 3u * (u32)sizeof(float);
    a->litb = f->nlit * (u32)sizeof(float);
    a->lsb = f->nlights * (u32)sizeof(float);
    a->v = fd_put(f->v, a->vb);
    u32 st_at = fd_top;
    a->st = fd_put(f->st, a->sb);
    *states = (view_gpu_state *)(void *)(fd.cpu + st_at);
    a->vol = fd_put(f->vol_xyz, a->volb);
    a->lit = fd_put(f->lit, a->litb);
    a->lights = fd_put(f->lights, a->lsb);
}

static const DkVtxAttribState scene_attr[8] = {
    { .bufferId = 0, .isFixed = 0, .offset = 0, .size = DkVtxAttribSize_3x32, .type = DkVtxAttribType_Float, .isBgra = 0 },
    { .bufferId = 0, .isFixed = 0, .offset = 12, .size = DkVtxAttribSize_2x32, .type = DkVtxAttribType_Float, .isBgra = 0 },
    { .bufferId = 0, .isFixed = 0, .offset = 20, .size = DkVtxAttribSize_4x8, .type = DkVtxAttribType_Unorm, .isBgra = 0 },
    { .bufferId = 0, .isFixed = 0, .offset = 24, .size = DkVtxAttribSize_4x8, .type = DkVtxAttribType_Unorm, .isBgra = 0 },
    { .bufferId = 0, .isFixed = 0, .offset = 28, .size = DkVtxAttribSize_1x32, .type = DkVtxAttribType_Uint, .isBgra = 0 },
    { .bufferId = 0, .isFixed = 0, .offset = 32, .size = DkVtxAttribSize_3x32, .type = DkVtxAttribType_Float, .isBgra = 0 },
    { .bufferId = 0, .isFixed = 0, .offset = 44, .size = DkVtxAttribSize_3x32, .type = DkVtxAttribType_Float, .isBgra = 0 },
    { .bufferId = 0, .isFixed = 0, .offset = 56, .size = DkVtxAttribSize_1x32, .type = DkVtxAttribType_Uint, .isBgra = 0 },
};
static const DkVtxBufferState scene_vbuf = { sizeof(view_gpu_vertex), 0 };
static const DkVtxAttribState vol_attr = { .bufferId = 0, .isFixed = 0, .offset = 0, .size = DkVtxAttribSize_3x32,
                                           .type = DkVtxAttribType_Float, .isBgra = 0 };
static const DkVtxBufferState vol_vbuf = { 12, 0 };

/* 2. (phase 0) or 4. (phase 1) */
static void scene_lists(DkCmdBuf cmd, const view_gpu_frame *f, int phase, const scene_at *a, const ubos *u, scene_fu *fu,
                        int self)
{
    int bound = 0, list_pushed = -1;
    u32 key = ~0u;
    for (u32 i = 0; i < f->ndraws; i++) {
        const view_gpu_draw *d = &f->draws[i];
        if ((d->list == 2) != phase || !d->count)
            continue;
        if (!bound && !(feat & F_FRAG)) {
            static const float grey[4] = { 0.5f, 0.5f, 0.5f, 1.0f };
            bind_shaders(cmd, &sh_scene_v, &sh_const_f);
            dkCmdBufBindVtxAttribState(cmd, scene_attr, 8);
            dkCmdBufBindVtxBufferState(cmd, &scene_vbuf, 1);
            dkCmdBufBindVtxBuffer(cmd, 0, a->v, a->vb ? a->vb : 16);
            dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, 0, u->vu, 256);
            dkCmdBufBindStorageBuffer(cmd, DkStage_Vertex, 0, a->lit, a->litb ? a->litb : 16);
            dkCmdBufBindStorageBuffer(cmd, DkStage_Vertex, 1, a->lights, a->lsb ? a->lsb : 16);
            dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, 0, u->cst, 256);
            dkCmdBufPushConstants(cmd, u->cst, 256, 0, sizeof grey, grey);
            list_pushed = -2;            /* nothing of fu to push */
            bound = 1;
        }
        if (!bound) {
            bind_shaders(cmd, &sh_scene_v, &sh_scene_f);
            dkCmdBufBindVtxAttribState(cmd, scene_attr, 8);
            dkCmdBufBindVtxBufferState(cmd, &scene_vbuf, 1);
            dkCmdBufBindVtxBuffer(cmd, 0, a->v, a->vb ? a->vb : 16);
            dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, 0, u->vu, 256);
            dkCmdBufBindStorageBuffer(cmd, DkStage_Vertex, 0, a->lit, a->litb ? a->litb : 16);
            dkCmdBufBindStorageBuffer(cmd, DkStage_Vertex, 1, a->lights, a->lsb ? a->lsb : 16);
            dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, 0, u->fu, align_up(sizeof *fu, 256));
            dkCmdBufBindStorageBuffer(cmd, DkStage_Fragment, 0, a->st, a->sb ? a->sb : 16);
            dkCmdBufBindStorageBuffer(cmd, DkStage_Fragment, 1, arena.gpu, ARENA_BYTES);
            DkResHandle tex[VIEW_GPU_TARGETS];
            for (int k = 0; k < VIEW_GPU_TARGETS; k++)
                tex[k] = dkMakeTextureHandle(t_pass[k].mb && k != self ? (u32)k : IMG_NONE, 0);
            dkCmdBufBindTextures(cmd, DkStage_Fragment, 0, tex, VIEW_GPU_TARGETS);
            bound = 1;
        }
        u32 list = d->list > 2 ? 2 : d->list;
        u32 zw = list != 2 && d->zwrite;
        u32 k = list | (d->depth & 7) << 2 | zw << 5 | (list == 2 ? ((d->src & 7) << 6 | (d->dst & 7) << 9) : 0);
        if (k != key) {
            key = k;
            if (list == 2) {
                set_depth(cmd, 1, 0, compare_of(d->depth), 0, DkCompareOp_Always, DkStencilOp_Keep, DkStencilOp_Keep);
                set_color(cmd, (feat & F_BLEND) != 0, blend_of(d->src, 1), blend_of(d->dst, 0), 1, 0);
            } else {
                set_depth(cmd, 1, zw, compare_of(d->depth), 1, DkCompareOp_Always, DkStencilOp_Replace, DkStencilOp_Keep);
                set_color(cmd, 0, DkBlendFactor_One, DkBlendFactor_Zero, 1, list == 1);
            }
        }
        if (list_pushed != -2 && (int)d->list != list_pushed) {
            fu->p0[3] = (float)d->list;
            dkCmdBufPushConstants(cmd, u->fu, align_up(sizeof *fu, 256), 0, sizeof *fu, fu);
            list_pushed = (int)d->list;
        }
        if (list != 2)
            dkCmdBufSetStencil(cmd, DkFace_FrontAndBack, 9, (uint8_t)((d->shadow ? 1 : 0) | (d->solid ? 8 : 0)), 0);
        dkCmdBufDraw(cmd, DkPrimitive_Triangles, d->count, 1, d->first, 0);
    }
}

/* 3. */
static void scene_shadows(DkCmdBuf cmd, const view_gpu_frame *f, const scene_at *a, const ubos *u)
{
    static const float zero[4];
    for (u32 n = 0; n < f->nvols; n++) {
        const view_gpu_volume *v = &f->vols[n];
        if (!v->count)
            continue;
        bind_shaders(cmd, &sh_vol_v, &sh_const_f);
        dkCmdBufBindVtxAttribState(cmd, &vol_attr, 1);
        dkCmdBufBindVtxBufferState(cmd, &vol_vbuf, 1);
        dkCmdBufBindVtxBuffer(cmd, 0, a->vol, a->volb ? a->volb : 16);
        dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, 0, u->vu, 256);
        dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, 0, u->cst, 256);
        dkCmdBufPushConstants(cmd, u->cst, 256, 0, sizeof zero, zero);
        set_depth(cmd, 1, 0, DkCompareOp_Greater, 1, DkCompareOp_Always, DkStencilOp_Invert, DkStencilOp_Keep);
        set_color(cmd, 0, DkBlendFactor_One, DkBlendFactor_Zero, 0, 0);
        dkCmdBufSetStencil(cmd, DkFace_FrontAndBack, 2, 0, 0);
        dkCmdBufDraw(cmd, DkPrimitive_Triangles, v->count, 1, v->first, 0);
        rect_shaders(cmd, u, &sh_const_f);
        set_depth(cmd, 0, 0, DkCompareOp_Always, 1, DkCompareOp_NotEqual, DkStencilOp_Replace, DkStencilOp_Keep);
        dkCmdBufSetStencil(cmd, DkFace_FrontAndBack, 6, v->kind == 1 ? 4 : 0, 2);
        float x0 = v->x0 < 0 ? 0 : v->x0, y0 = v->y0 < 0 ? 0 : v->y0;
        float x1 = v->x1 + 1 > (float)f->w ? (float)f->w : v->x1 + 1, y1 = v->y1 + 1 > (float)f->h ? (float)f->h : v->y1 + 1;
        if (x1 > x0 && y1 > y0)
            rect_draw(cmd, u, x0, y0, x1, y1, f);
    }
    rect_shaders(cmd, u, &sh_const_f);
    set_depth(cmd, 0, 0, DkCompareOp_Always, 1, DkCompareOp_Equal, DkStencilOp_Keep, DkStencilOp_Keep);
    set_color(cmd, 1, DkBlendFactor_Zero, DkBlendFactor_SrcColor, 1, 0);
    dkCmdBufSetStencil(cmd, DkFace_FrontAndBack, 0, 5, 5);
    float s = (float)f->shadow_scale / 256.0f, col[4] = { s, s, s, 1 };
    dkCmdBufPushConstants(cmd, u->cst, 256, 0, sizeof col, col);
    rect_draw(cmd, u, 0, 0, (float)f->w, (float)f->h, f);
}

/* one scene into color/depth, at scale; self: the target picture being drawn into (-1: the screen) */
static void scene_draw(DkCmdBuf cmd, const view_gpu_frame *f, const scene_at *a, const gimg *color, const gimg *depth,
                       float scale, int self)
{
    ubos u;
    u.vu = fd_put(NULL, 256);
    u.rect = fd_put(NULL, 256);
    u.fu = fd_put(NULL, align_up(sizeof(scene_fu), 256));
    u.bg = fd_put(NULL, 256);
    u.cst = fd_put(NULL, 256);

    DkImageView cv, dv;
    dkImageViewDefaults(&cv, &color->img);
    dkImageViewDefaults(&dv, &depth->img);
    dkCmdBufBindRenderTarget(cmd, &cv, &dv);
    dkCmdBufSetViewports(cmd, 0, &(DkViewport){ 0.0f, 0.0f, (float)color->w, (float)color->h, 0.0f, 1.0f }, 1);
    dkCmdBufSetScissors(cmd, 0, &(DkScissor){ 0, 0, color->w, color->h }, 1);
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(cmd, &rs);
    set_color(cmd, 0, DkBlendFactor_One, DkBlendFactor_Zero, 1, 0);
    dkCmdBufClearColorFloat(cmd, 0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 1.0f);
    dkCmdBufClearDepthStencil(cmd, true, 0.0f, 0xff, 0);

    float zs = f->zmax > 0 ? 1.0f / (f->zmax * 1.0001f) : 1.0f;
    /* the target's size, the depth scale; then the 3D scene's shift (a temporal upscaler's: none here) */
    float vu[8] = { (float)f->w, (float)f->h, zs, 0, 0, 0, 0, 0 };
    dkCmdBufPushConstants(cmd, u.vu, 256, 0, sizeof vu, vu);

    /* 1. */
    rect_shaders(cmd, &u, &sh_bg_f);
    set_depth(cmd, 0, 0, DkCompareOp_Always, 0, DkCompareOp_Always, DkStencilOp_Keep, DkStencilOp_Keep);
    float bg[16] = { f->bg_c0[0], f->bg_c0[1], f->bg_c0[2], (float)scale, f->bg_ga[0], f->bg_ga[1], f->bg_ga[2], f->bg_x0,
                     f->bg_gb[0], f->bg_gb[1], f->bg_gb[2], f->bg_y0, (float)(f->fog_col >> 16 & 255),
                     (float)(f->fog_col >> 8 & 255), (float)(f->fog_col & 255), (float)f->bg_fog };
    dkCmdBufPushConstants(cmd, u.bg, 256, 0, sizeof bg, bg);
    if (feat & F_BG)
        rect_draw(cmd, &u, 0, 0, (float)f->w, (float)f->h, f);

    /* the punch-through list: scene_fsh makes the alpha test (ia >= alpha_ref) and outputs its answer as
     * the alpha, 0 or 1; the GPU keeps the pixels with 1 */
    dkCmdBufSetAlphaRef(cmd, 0.5f);

    scene_fu fu;
    memset(&fu, 0, sizeof fu);
    fu.p0[0] = (float)scale;
    fu.p0[1] = (float)f->alpha_ref;
    fu.p0[2] = f->fog_density;
    fu.p1[0] = (u32)f->fog_on;
    fu.p1[1] = f->fog_col;
    fu.p1[2] = f->fog_col_vert;
    memcpy(fu.fog, f->fog_tab, sizeof f->fog_tab);

    if (feat & F_GEOM)
        scene_lists(cmd, f, 0, a, &u, &fu, self);
    if ((feat & F_SHADOW) && f->nvols && f->shadow_scale < 256)
        scene_shadows(cmd, f, a, &u);
    if (feat & F_TRANS)
        scene_lists(cmd, f, 1, a, &u, &fu, self);
}

/*---- passes into textures (section 78) ----------------------------------------*/

static unsigned pass_states(view_gpu_state *states, u32 n, unsigned drawn, int self)
{
    unsigned stale = 0;
    for (u32 i = 0; i < n; i++) {
        view_gpu_state *s = &states[i];
        if (!s->target)
            continue;
        u32 k = s->target - 1;
        if (k >= VIEW_GPU_TARGETS || (int)k == self || !t_pass[k].mb || t_pass[k].w != s->tex_w + 2 * s->target_ox ||
            t_pass[k].h != s->tex_h) {
            s->target = s->target_ox = 0;
            s->tex_w = 0;
            stale++;
        } else if (!(drawn >> k & 1)) {
            stale++;
        }
    }
    return stale;
}

static unsigned pass_picture(const view_gpu_frame *f)
{
    int k = f->target - 1;
    if (k < 0 || k >= VIEW_GPU_TARGETS || f->w < 1 || f->h < 1 || f->w > 4096 || f->h > 4096)
        return 0;
    if (!t_pass[k].mb || t_pass[k].w != (u32)f->w || t_pass[k].h != (u32)f->h) {
        if (gimg_make(&t_pass[k], (u32)f->w, (u32)f->h, DkImageFormat_RGBA8_Unorm, DkImageFlags_UsageRender) ||
            gimg_make(&t_pass_ds[k], (u32)f->w, (u32)f->h, DkImageFormat_ZF32_X24S8, DkImageFlags_UsageRender)) {
            gimg_free(&t_pass[k]);
            gimg_free(&t_pass_ds[k]);
        }
        desc_dirty = 1;
    }
    return t_pass[k].mb ? 1u << k : 0;
}


/*---- the check (gpucheck=1): what the shaders and the vertex fetch would read --------*/

void nx_gpu_check(int on) { check_on = on; }
void nx_gpu_stage(int on) { stage_on = on; }
const char *nx_gpu_last(void) { return last_desc; }

static void bad(const view_gpu_frame *f, const char *fmt, u32 a, u32 b, u32 c)
{
    if (check_lines >= 60)
        return;
    if (++check_lines == 60) {
        printf("vf4-nx: gpucheck: more problems not shown\n");
        return;
    }
    char m[160];
    snprintf(m, sizeof m, fmt, a, b, c);
    printf("vf4-nx: gpucheck vblank %u target %d: %s\n", f->frame, f->target, m);
}

static void check_frame(const view_gpu_frame *f)
{
    if (f->w < 1 || f->h < 1 || f->w > 4096 || f->h > 4096)
        bad(f, "size %u x %u", (u32)f->w, (u32)f->h, 0);
    for (u32 i = 0; i < f->ndraws; i++) {
        const view_gpu_draw *d = &f->draws[i];
        if (!d->count)
            continue;
        if ((u64)d->first + d->count > f->nv) {
            bad(f, "draw %u: vertices %u + %u", i, d->first, d->count);
            continue;
        }
        if (d->count % 3)
            bad(f, "draw %u: %u vertices, not triangles", i, d->count, 0);
        for (u32 j = d->first; j < d->first + d->count; j++) {
            const view_gpu_vertex *v = &f->v[j];
            if (v->state >= f->nst) {
                bad(f, "vertex %u: state %u of %u", j, v->state, f->nst);
                continue;
            }
            if (v->lit) {
                u64 r = (u64)(v->lit - 1) * VIEW_GPU_LIT_FLOATS;
                if (r + 10 > f->nlit) {
                    bad(f, "vertex %u: strip record %u, %u floats", j, v->lit, f->nlit);
                } else {
                    float set = f->lit[r + 8];
                    u64 s = set >= 0 && set < 1e6f ? (u64)set * VIEW_GPU_LIGHTSET_FLOATS : ~0ull;
                    if (s == ~0ull || s + VIEW_GPU_LIGHTSET_FLOATS > f->nlights)
                        bad(f, "vertex %u: light set %u, %u floats", j, (u32)set, f->nlights);
                }
            }
        }
    }
    for (u32 i = 0; i < f->nst; i++) {
        const view_gpu_state *s = &f->st[i];
        if (!s->tex_w || s->target)
            continue;
        u64 n = 0;
        u32 lv = s->tex_levels ? s->tex_levels : 1;
        for (u32 l = 0; l < lv && l < 12; l++)
            n += (u64)(s->tex_w >> l) * (s->tex_h >> l);
        if ((s->tex_w & (s->tex_w - 1)) || (s->tex_h & (s->tex_h - 1)) || !s->tex_h)
            bad(f, "state %u: texture %u x %u", i, s->tex_w, s->tex_h);
        else if (lv > 1 && (!(s->tex_w >> (lv - 1)) || !(s->tex_h >> (lv - 1))))
            bad(f, "state %u: texture %#x (height << 16 | width) with %u levels", i, s->tex_w | s->tex_h << 16, lv);
        if (s->tex_at + n > VIEW_GPU_ARENA)
            bad(f, "state %u: texels %u + %u past the arena", i, s->tex_at, (u32)n);
    }
    for (u32 i = 0; i < f->nvols; i++) {
        const view_gpu_volume *v = &f->vols[i];
        if ((u64)v->first + v->count > f->nvol_xyz)
            bad(f, "volume %u: corners %u + %u", i, v->first, v->count);
    }
}

/*---- a frame ------------------------------------------------------------------------*/

void nx_gpu_shot(unsigned first, unsigned n, const char *path_fmt)
{
    mutexLock(&lock);
    snprintf(shot_fmt, sizeof shot_fmt, "%s", path_fmt);
    shot_first = first;
    shot_n = n;
    mutexUnlock(&lock);
}

static void shot_record(DkCmdBuf cmd, unsigned frame)
{
    unsigned first, n;
    mutexLock(&lock);
    first = shot_first;
    n = shot_n;
    mutexUnlock(&lock);
    if (!n || frame < first || frame >= first + n)
        return;
    u32 bytes = t_color.w * t_color.h * 4;
    if (shot_buf.size < bytes) {
        gbuf_free(&shot_buf);
        if (gbuf_make(&shot_buf, bytes, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached))
            return;
    }
    DkImageView v;
    dkImageViewDefaults(&v, &t_color.img);
    DkImageRect r = { 0, 0, 0, t_color.w, t_color.h, 1 };
    DkCopyBuf dst = { shot_buf.gpu, 0, 0 };
    dkCmdBufBarrier(cmd, DkBarrier_Fragments, 0);
    dkCmdBufCopyImageToBuffer(cmd, &v, &r, &dst, 0);
    shot_pending = 1;
    shot_frame = frame;
    shot_w = t_color.w;
    shot_h = t_color.h;
}

int nx_gpu_busy(double *ms)
{
    *ms = busy_ms;
    int n = busy_new;
    busy_new = 0;
    return n;
}

void nx_gpu_after(void)
{
    if (ts_pending) {                    /* the scene's GPU time: the second u64 of each report */
        ts_pending = 0;
        const volatile u64 *t = (const volatile u64 *)ts.cpu;
        u64 a = t[1] ? t[1] : t[0], b = t[3] ? t[3] : t[2];
        if (a && b > a) {
            busy_ms = (double)dkTimestampToNs(b - a) / 1e6;
            busy_new = 1;
        }
    }
    if (!shot_pending)
        return;
    shot_pending = 0;
    char path[128];
    snprintf(path, sizeof path, shot_fmt, shot_frame);
    FILE *f = fopen(path, "wb");
    if (!f)
        return;
    fprintf(f, "P6\n%u %u\n255\n", shot_w, shot_h);
    static u8 row[4096 * 3];
    for (u32 y = 0; y < shot_h; y++) {
        const u8 *s = shot_buf.cpu + (size_t)y * shot_w * 4;
        for (u32 x = 0; x < shot_w; x++) {
            row[x * 3] = s[x * 4];
            row[x * 3 + 1] = s[x * 4 + 1];
            row[x * 3 + 2] = s[x * 4 + 2];
        }
        fwrite(row, 1, shot_w * 3, f);
    }
    fclose(f);
    printf("vf4-nx: picture of vertical blank %u saved (%s)\n", shot_frame, path);
}

const DkImage *nx_gpu_draw(DkCmdBuf cmd, unsigned height, unsigned *w, unsigned *h, unsigned *serial, unsigned *frame)
{
    mutexLock(&lock);
    int r = -1;
    if (pk_nwait > 0) {
        /* the oldest: with the strips made on a thread of their own (view.c, patches/0003) a frame
         * comes a varying time after its vertical blank, and two may fall within one of the
         * screen's; the newest alone passed the other over and showed one twice. A third one
         * replaces the older of two (nx_gpu_submit) */
        r = pk_reading = pk_wait[0];
        pk_wait[0] = pk_wait[1];
        pk_nwait--;
    }
    mutexUnlock(&lock);
    if (r >= 0) {
        packet *pkt = &pk[r];
        const view_gpu_frame *f = &pkt->h.f;
        int stage_told = 0;
        if (stage_on) {
            unsigned n = sizeof stage_tab / sizeof stage_tab[0];
            unsigned st = stat_drawn / STAGE_FRAMES;
            if (st >= n)
                st = n - 1;
            feat = stage_tab[st].feat;
            if ((int)st != stage_now) {
                stage_now = (int)st;
                printf("vf4-nx: gpustage %u of %u from vblank %u: %s\n", st + 1, n, f->frame, stage_tab[st].what);
                stage_told = 1;
            }
        }
        if (check_on) {
            for (int i = 0; i < pkt->npass; i++)
                check_frame(&pkt->pass[i].f);
            check_frame(f);
        }
        unsigned per_list[3] = { 0, 0, 0 };
        char d0[96] = "";
        for (u32 i = 0; i < f->ndraws; i++) {
            const view_gpu_draw *d = &f->draws[i];
            per_list[d->list > 2 ? 2 : d->list]++;
            if (i == 0)
                snprintf(d0, sizeof d0, "; draw 0: list %u, %u vertices, depth %u, blend %u/%u, state 0 texture %ux%u",
                         d->list, d->count, d->depth, d->src, d->dst, f->nst ? f->st[0].tex_w : 0,
                         f->nst ? f->st[0].tex_h : 0);
        }
        snprintf(last_desc, sizeof last_desc,
                 "vblank %u: %u vertices, %u states, %u draws (%u opaque, %u punch-through, %u translucent), "
                 "%u volumes (%u corners), shadow %d, %u + %u light floats, %d passes, %d x %d at %u lines%s",
                 f->frame, f->nv, f->nst, f->ndraws, per_list[0], per_list[1], per_list[2], f->nvols, f->nvol_xyz,
                 f->shadow_scale, f->nlit, f->nlights, pkt->npass, f->w, f->h, height, d0);
        if (stage_told) {
            printf("vf4-nx:   its first frame: %s\n", last_desc);
            fflush(stdout);
        }

        /* the texels that changed up to this frame, into the arena */
        mutexLock(&lock);
        size_t take = pkt->up_end < up_n ? pkt->up_end : up_n;
        u32 lo = ~0u, hi = 0;
        for (size_t i = 0; i < take; i += 2 + up[i + 1]) {
            u32 at = up[i], n = up[i + 1];
            if ((size_t)at + n > VIEW_GPU_ARENA)
                continue;
            memcpy(arena.cpu + (size_t)at * 4, up + i + 2, (size_t)n * 4);
            if (at < lo)
                lo = at;
            if (at + n > hi)
                hi = at + n;
        }
        memmove(up, up + take, (up_n - take) * 4);
        up_n -= take;
        for (int i = 0; i < pk_nwait; i++)
            pk[pk_wait[i]].up_end = pk[pk_wait[i]].up_end > take ? pk[pk_wait[i]].up_end - take : 0;
        mutexUnlock(&lock);
        if (hi > lo)
            dkMemBlockFlushCpuCache(arena.mb, lo * 4, (hi - lo) * 4);

        /* room for the frame's data and its passes' */
        u32 need = held_bytes(f) + 8 * 1024;
        for (int i = 0; i < pkt->npass; i++)
            need += held_bytes(&pkt->pass[i].f) + 8 * 1024;
        if (need > fd.size) {
            u32 s = fd.size;
            while (s < need)
                s *= 2;
            gbuf_free(&fd);
            if (gbuf_make(&fd, s, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached)) {
                printf("vf4-nx: no GPU memory for a frame (%u bytes)\n", s);
                mutexLock(&lock);
                pk_reading = -1;
                mutexUnlock(&lock);
                goto done;
            }
        }
        fd_top = 0;

        unsigned pass_bits = 0;
        for (int i = 0; i < pkt->npass; i++)
            pass_bits |= pass_picture(&pkt->pass[i].f);
        /* the picture at height lines, 4:3 (any height: the shaders take a scale that is not whole) */
        if (height < 240 || height > 1440)
            height = 480;
        float sc = f->h > 0 ? (float)height / (float)f->h : 1.0f;
        u32 th = height, tw = (u32)((float)f->w * sc + 0.5f);
        if (!t_color.mb || t_color.w != tw || t_color.h != th) {
            gimg_make(&t_color, tw, th, DkImageFormat_RGBA8_Unorm, DkImageFlags_UsageRender);
            gimg_make(&t_ds, tw, th, DkImageFormat_ZF32_X24S8, DkImageFlags_UsageRender);
            pic_serial++;
        }
        if (desc_dirty)
            desc_write();
        dkCmdBufBarrier(cmd, DkBarrier_None,
                        DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader | DkInvalidateFlags_Image |
                            DkInvalidateFlags_Descriptors);
        memset(ts.cpu, 0, 64);
        dkCmdBufReportCounter(cmd, DkCounter_Timestamp, ts.gpu);
        dkCmdBufBindImageDescriptorSet(cmd, desc.gpu, DESC_IMAGES);
        dkCmdBufBindSamplerDescriptorSet(cmd, desc.gpu + 256, 1);

        /* the passes into textures made for this frame, first */
        unsigned done_bits = 0;
        for (int i = 0; i < pkt->npass; i++) {
            const view_gpu_frame *pf = &pkt->pass[i].f;
            int k = pf->target - 1;
            if (!(pass_bits >> k & 1) || !pf->nv)
                continue;
            scene_at a;
            view_gpu_state *states;
            scene_upload(&a, pf, &states);
            pass_states(states, pf->nst, done_bits, k);
            if (!(feat & F_TEX))
                for (u32 j = 0; j < pf->nst; j++)
                    states[j].tex_w = 0;
            scene_draw(cmd, pf, &a, &t_pass[k], &t_pass_ds[k], 1, k);
            done_bits |= 1u << k;
        }
        if (done_bits)
            dkCmdBufBarrier(cmd, DkBarrier_Fragments, DkInvalidateFlags_Image);

        scene_at a;
        view_gpu_state *states;
        scene_upload(&a, f, &states);
        pass_states(states, f->nst, done_bits, -1);
        if (!(feat & F_TEX))
            for (u32 i = 0; i < f->nst; i++)
                states[i].tex_w = 0;
        dkMemBlockFlushCpuCache(fd.mb, 0, fd_top);
        if (t_color.mb && t_ds.mb) {
            scene_draw(cmd, f, &a, &t_color, &t_ds, sc, -1);
            have_picture = 1;
            last_frame = f->frame;
            shot_record(cmd, f->frame);
        }
        dkCmdBufBarrier(cmd, DkBarrier_Fragments, DkInvalidateFlags_Image);
        dkCmdBufReportCounter(cmd, DkCounter_Timestamp, ts.gpu + 16);
        ts_pending = 1;
        stat_drawn++;
        mutexLock(&lock);
        pk_reading = -1;
        mutexUnlock(&lock);
    }
done:
    *w = t_color.w;
    *h = t_color.h;
    *serial = pic_serial;
    *frame = last_frame;
    return have_picture ? &t_color.img : NULL;
}

void nx_gpu_quit(void)
{
    view_host_gpu_passes(0);
    for (int k = 0; k < VIEW_GPU_TARGETS; k++) {
        gimg_free(&t_pass[k]);
        gimg_free(&t_pass_ds[k]);
    }
    gimg_free(&t_color);
    gimg_free(&t_ds);
    gimg_free(&t_none);
    gbuf_free(&shot_buf);
    gbuf_free(&desc);
    gbuf_free(&ts);
    gbuf_free(&fd);
    gbuf_free(&arena);
    if (code_mem)
        dkMemBlockDestroy(code_mem);
    code_mem = NULL;
}
