/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Mixing the machine's sound streams to memory with an OpenAL
 *          loopback device (ALC_SOFT_loopback), next to the normal output.
 */
#ifndef SND_LOOPBACK_H
#define SND_LOOPBACK_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sound_loopback_t sound_loopback_t;

/* All calls must come from the thread that opened it: its context is current
   on that thread only, and the output's context stays as it is elsewhere.
   Returns NULL if OpenAL lacks what this needs. */
extern sound_loopback_t *sound_loopback_open(int rate);
extern void              sound_loopback_close(sound_loopback_t *lb);

extern void sound_loopback_set_gain(sound_loopback_t *lb, float gain);

/* Queues a block of 16-bit stereo that starts at start seconds. Blocks of a
   stream that follow each other to within tolerance seconds are joined
   without a seam; otherwise the stream is lined up with the clock again. */
extern void sound_loopback_feed(sound_loopback_t *lb, const void *stream, const int16_t *buf,
                                int frames, int rate, double start, double tolerance);

/* Mixes the next frames of 16-bit stereo. */
extern void sound_loopback_render(sound_loopback_t *lb, int16_t *buf, int frames);

#ifdef __cplusplus
}
#endif

#endif /*SND_LOOPBACK_H*/
