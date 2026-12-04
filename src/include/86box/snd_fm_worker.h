/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Sample generation of an FM synth on a thread of its own.
 *
 *          The emulation thread queues every access to the synth core in
 *          order, with the sample position it happens at, and the worker
 *          renders up to that position before it applies the access. The
 *          output is the same as rendering on the emulation thread.
 */
#ifndef SOUND_FM_WORKER_H
#define SOUND_FM_WORKER_H

typedef struct fm_worker_t fm_worker_t;

/* Renders samples [from, to) of the current block. Runs on the worker. */
typedef void (*fm_worker_render_t)(void *priv, int from, int to);
/* Applies an access to the core; what addr means is up to the synth.
   Runs on the worker. */
typedef void (*fm_worker_apply_t)(void *priv, uint32_t addr, uint8_t val);

extern fm_worker_t *fm_worker_create(void *priv, fm_worker_render_t render, fm_worker_apply_t apply);
extern void         fm_worker_close(fm_worker_t *w);

/* Render up to pos, then apply the access. */
extern void fm_worker_write(fm_worker_t *w, int pos, uint32_t addr, uint8_t val);
/* Render up to pos, without waiting. */
extern void fm_worker_advance(fm_worker_t *w, int pos);
/* Render up to pos and wait until everything queued is done, so that the
   emulation thread can read the rendered samples and the core. */
extern void fm_worker_sync(fm_worker_t *w, int pos);
/* The block was consumed: positions start over at 0. */
extern void fm_worker_reset(fm_worker_t *w);

#endif /*SOUND_FM_WORKER_H*/
