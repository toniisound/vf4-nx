/* vf4-nx: the AICA's sound (44,100 Hz, stereo, s16) through audren. */
#ifndef VF4NX_AUDIO_H
#define VF4NX_AUDIO_H

int nx_audio_init(void);                          /* 0, or -1 (the game runs silent) */
/* the machine's thread, once a frame: queues n stereo frames */
void nx_audio_push(const short *s, unsigned n);
/* stereo frames queued and not yet played (for the pacing) */
unsigned nx_audio_queued(void);
void nx_audio_quit(void);

#endif
