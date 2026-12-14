/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          A sound device's sample generation on a thread of its own.
 *
 *          The emulation thread queues every access to the device's
 *          rendering state in order, with the sample position it happens
 *          at, and the worker renders up to that position before it
 *          applies the access. The output is the same as rendering on the
 *          emulation thread.
 */
#ifndef SOUND_WORKER_H
#define SOUND_WORKER_H

typedef struct snd_worker_t snd_worker_t;

/* Renders samples [from, to) of the current block. Runs on the worker. */
typedef void (*snd_worker_render_t)(void *priv, int from, int to);
/* Applies an access to the rendering state; what addr and val mean is up
   to the device.
   Runs on the worker. */
typedef void (*snd_worker_apply_t)(void *priv, uint32_t addr, uint8_t val);

extern snd_worker_t *snd_worker_create(void *priv, snd_worker_render_t render, snd_worker_apply_t apply);
extern void          snd_worker_close(snd_worker_t *w);

/* Render up to pos, then apply the access. */
extern void snd_worker_write(snd_worker_t *w, int pos, uint32_t addr, uint8_t val);
/* Render up to pos, without waiting. */
extern void snd_worker_advance(snd_worker_t *w, int pos);
/* Render up to pos and wait until everything queued is done, so that the
   emulation thread can read the rendered samples and the rendering
   state. */
extern void snd_worker_sync(snd_worker_t *w, int pos);
/* The block was consumed: positions start over at 0. */
extern void snd_worker_reset(snd_worker_t *w);

#endif /*SOUND_WORKER_H*/
