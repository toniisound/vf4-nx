/* vf4-nx: audren voice at 44,100 Hz (the renderer resamples to 48 kHz).
 * A ring of BUFS wave buffers of up to BUF_FRAMES stereo frames each. */
#include "nx_audio.h"

#include <malloc.h>
#include <string.h>
#include <switch.h>

#define RATE 44100
#define BUFS 8
#define BUF_FRAMES 1024                  /* ~23 ms; a frame of the game is 735 */

static const AudioRendererConfig cfg = {
    .output_rate = AudioRendererOutputRate_48kHz,
    .num_voices = 2,
    .num_effects = 0,
    .num_sinks = 1,
    .num_mix_objs = 1,
    .num_mix_buffers = 2,
};

static AudioDriver drv;
static AudioDriverWaveBuf wb[BUFS];
static short *pool;
static int ok, next;

int nx_audio_init(void)
{
    size_t size = (BUFS * BUF_FRAMES * 4 + AUDREN_MEMPOOL_ALIGNMENT - 1) & ~(size_t)(AUDREN_MEMPOOL_ALIGNMENT - 1);
    if (R_FAILED(audrenInitialize(&cfg)))
        return -1;
    if (R_FAILED(audrvCreate(&drv, &cfg, 2))) {
        audrenExit();
        return -1;
    }
    pool = memalign(AUDREN_MEMPOOL_ALIGNMENT, size);
    memset(pool, 0, size);
    armDCacheFlush(pool, size);
    int mp = audrvMemPoolAdd(&drv, pool, size);
    audrvMemPoolAttach(&drv, mp);
    static const u8 channels[2] = { 0, 1 };
    audrvDeviceSinkAdd(&drv, AUDREN_DEFAULT_DEVICE_NAME, 2, channels);
    audrvUpdate(&drv);
    audrenStartAudioRenderer();

    audrvVoiceInit(&drv, 0, 2, PcmFormat_Int16, RATE);
    audrvVoiceSetDestinationMix(&drv, 0, AUDREN_FINAL_MIX_ID);
    audrvVoiceSetMixFactor(&drv, 0, 1.0f, 0, 0);
    audrvVoiceSetMixFactor(&drv, 0, 0.0f, 0, 1);
    audrvVoiceSetMixFactor(&drv, 0, 0.0f, 1, 0);
    audrvVoiceSetMixFactor(&drv, 0, 1.0f, 1, 1);
    audrvVoiceStart(&drv, 0);
    for (int i = 0; i < BUFS; i++) {
        memset(&wb[i], 0, sizeof wb[i]);
        wb[i].data_raw = pool;
        wb[i].size = size;
        wb[i].start_sample_offset = i * BUF_FRAMES;
        wb[i].end_sample_offset = i * BUF_FRAMES;
        wb[i].state = AudioDriverWaveBufState_Done;
    }
    ok = 1;
    return 0;
}

void nx_audio_push(const short *s, unsigned n)
{
    if (!ok || !n)
        return;
    audrvUpdate(&drv);
    while (n) {
        AudioDriverWaveBuf *b = &wb[next];
        if (b->state != AudioDriverWaveBufState_Done && b->state != AudioDriverWaveBufState_Free)
            return;                      /* full: the newest is dropped (the pacing keeps this rare) */
        unsigned k = n > BUF_FRAMES ? BUF_FRAMES : n;
        short *dst = pool + (size_t)next * BUF_FRAMES * 2;
        memcpy(dst, s, k * 4);
        armDCacheFlush(dst, k * 4);
        b->start_sample_offset = next * BUF_FRAMES;
        b->end_sample_offset = next * BUF_FRAMES + k;
        audrvVoiceAddWaveBuf(&drv, 0, b);
        next = (next + 1) % BUFS;
        s += k * 2;
        n -= k;
    }
    audrvVoiceStart(&drv, 0);
    audrvUpdate(&drv);
}

unsigned nx_audio_queued(void)
{
    if (!ok)
        return 0;
    unsigned q = 0;
    for (int i = 0; i < BUFS; i++)
        if (wb[i].state == AudioDriverWaveBufState_Queued || wb[i].state == AudioDriverWaveBufState_Playing)
            q += wb[i].end_sample_offset - wb[i].start_sample_offset;
    return q;
}

void nx_audio_quit(void)
{
    if (!ok)
        return;
    audrvVoiceStop(&drv, 0);
    audrvClose(&drv);
    audrenExit();
    free(pool);
    ok = 0;
}
