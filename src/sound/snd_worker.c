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
 *          A single-producer ring of commands: the emulation thread queues
 *          them, the worker runs them in order. Waiting uses the reset,
 *          check again, wait pattern, which works with manual and auto
 *          reset events alike. The data of accesses that carry some goes
 *          into a second ring, in the same order.
 *
 * Authors: Andreas Zdziarstek (https://github.com/gmcn42)
 *
 *          Copyright 2026 Andreas Zdziarstek.
 */
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/thread.h>
#include <86box/snd_worker.h>

#define SND_WORKER_RING 4096 /* Commands, a power of two. */
#define SND_WORKER_MASK (SND_WORKER_RING - 1)

enum {
    SND_CMD_RENDER = 0,
    SND_CMD_WRITE,
    SND_CMD_WRITE_DATA,
    SND_CMD_RESET,
    SND_CMD_QUIT
};

typedef struct snd_cmd_t {
    uint8_t  type;
    uint8_t  val;
    int32_t  pos;
    uint32_t addr;
    uint32_t len; /* SND_CMD_WRITE_DATA: bytes in the data ring */
} snd_cmd_t;

struct snd_worker_t {
    snd_cmd_t ring[SND_WORKER_RING];

    atomic_uint head;     /* Commands queued, written by the emulation thread. */
    atomic_uint tail;     /* Commands done, written by the worker. */
    atomic_int  sleeping; /* The worker waits for commands. */
    atomic_int  waiting;  /* The emulation thread waits for the worker. */
    uint32_t    queued;   /* The emulation thread's copy of head. */

    /* When to wake the worker for an advance, emulation thread only. */
    int      block;       /* Position of the last sync, the length of a block. */
    int      last_pos;    /* Position of the last advance. */
    int      wake_pos;    /* Position and commands queued at the last one that */
    uint32_t wake_queued; /* was passed on. */

    void               *priv;
    snd_worker_render_t render;
    snd_worker_apply_t  apply;
    int                 wpos; /* Rendered position in the block, worker only. */

    /* Data of SND_CMD_WRITE_DATA: each access's bytes in one piece, from
       the next multiple of 4 (or the ring's start, if they would wrap). */
    snd_worker_apply_data_t apply_data;
    uint8_t                *data;
    uint32_t                data_size;
    uint32_t                data_head; /* Bytes queued, emulation thread only. */
    atomic_uint             data_tail; /* Bytes done, written by the worker. */
    uint32_t                data_rd;   /* Worker only. */

    event_t  *work_ev;
    event_t  *done_ev;
    thread_t *thread;
};

static void
snd_worker_thread(void *param)
{
    snd_worker_t *w    = (snd_worker_t *) param;
    uint32_t      tail = atomic_load_explicit(&w->tail, memory_order_relaxed);

    for (;;) {
        uint32_t head = atomic_load_explicit(&w->head, memory_order_acquire);

        if (tail == head) {
            atomic_store(&w->sleeping, 1);
            thread_reset_event(w->work_ev);
            if (atomic_load(&w->head) == tail)
                thread_wait_event(w->work_ev, -1);
            atomic_store(&w->sleeping, 0);
            continue;
        }

        while (tail != head) {
            const snd_cmd_t *cmd = &w->ring[tail & SND_WORKER_MASK];

            switch (cmd->type) {
                case SND_CMD_RENDER:
                case SND_CMD_WRITE:
                case SND_CMD_WRITE_DATA:
                    if (cmd->pos > w->wpos) {
                        w->render(w->priv, w->wpos, cmd->pos);
                        w->wpos = cmd->pos;
                    }
                    if (cmd->type == SND_CMD_WRITE)
                        w->apply(w->priv, cmd->addr, cmd->val);
                    else if (cmd->type == SND_CMD_WRITE_DATA) {
                        const uint32_t need = (cmd->len + 3) & ~3u;
                        uint32_t       off  = w->data_rd & (w->data_size - 1);
                        if ((off + need) > w->data_size) {
                            w->data_rd += w->data_size - off;
                            off = 0;
                        }
                        w->apply_data(w->priv, cmd->addr, w->data + off, cmd->len);
                        w->data_rd += need;
                        atomic_store_explicit(&w->data_tail, w->data_rd, memory_order_release);
                    }
                    break;

                case SND_CMD_RESET:
                    w->wpos = 0;
                    break;

                case SND_CMD_QUIT:
                    atomic_store(&w->tail, tail + 1);
                    thread_set_event(w->done_ev);
                    return;

                default:
                    break;
            }
            tail++;
        }

        atomic_store(&w->tail, tail);
        if (atomic_load(&w->waiting))
            thread_set_event(w->done_ev);
    }
}

/* Waits until the worker has done the first target commands. */
static void
snd_worker_wait(snd_worker_t *w, const uint32_t target)
{
    if ((int32_t) (atomic_load_explicit(&w->tail, memory_order_acquire) - target) >= 0)
        return;

    atomic_store(&w->waiting, 1);
    /* Writes don't wake the worker, so it may sleep on queued commands. */
    if (atomic_load(&w->sleeping))
        thread_set_event(w->work_ev);
    for (;;) {
        if ((int32_t) (atomic_load(&w->tail) - target) >= 0)
            break;
        thread_reset_event(w->done_ev);
        if ((int32_t) (atomic_load(&w->tail) - target) >= 0)
            break;
        thread_wait_event(w->done_ev, -1);
    }
    atomic_store(&w->waiting, 0);
}

static void
snd_worker_push(snd_worker_t *w, const uint8_t type, const int pos, const uint32_t addr, const uint8_t val,
                const uint32_t len, const int wake)
{
    const uint32_t head = w->queued;
    snd_cmd_t     *cmd;

    /* Full: wait for the worker to free a slot. */
    if ((head - atomic_load_explicit(&w->tail, memory_order_acquire)) >= SND_WORKER_RING)
        snd_worker_wait(w, head - SND_WORKER_RING + 1);

    cmd       = &w->ring[head & SND_WORKER_MASK];
    cmd->type = type;
    cmd->val  = val;
    cmd->addr = addr;
    cmd->pos  = pos;
    cmd->len  = len;

    w->queued = head + 1;
    atomic_store(&w->head, head + 1);
    if (wake && atomic_load(&w->sleeping))
        thread_set_event(w->work_ev);
}

/* Writes only queue: the next advance, sync or wait wakes the worker. */
void
snd_worker_write(snd_worker_t *w, const int pos, const uint32_t addr, const uint8_t val)
{
    snd_worker_push(w, SND_CMD_WRITE, pos, addr, val, 0, 0);
}

/* Like writes, queues only. */
void
snd_worker_write_data(snd_worker_t *w, const int pos, const uint32_t addr, const void *data, const uint32_t len)
{
    const uint32_t need = (len + 3) & ~3u;

    /* Only for workers from snd_worker_create_data(), and at most half the
       data ring per access (snd_worker.h). */
    if ((w->data == NULL) || (need > (w->data_size / 2)))
        fatal("snd_worker: a data access of %u bytes does not fit\n", len);

    const uint32_t off  = w->data_head & (w->data_size - 1);
    const uint32_t skip = ((off + need) > w->data_size) ? (w->data_size - off) : 0;

    /* Full: wait until the worker has done everything queued, which
       empties the data ring. */
    if ((w->data_head + skip + need - atomic_load_explicit(&w->data_tail, memory_order_acquire)) > w->data_size)
        snd_worker_wait(w, w->queued);

    w->data_head += skip;
    memcpy(w->data + (w->data_head & (w->data_size - 1)), data, len);
    w->data_head += need;
    snd_worker_push(w, SND_CMD_WRITE_DATA, pos, addr, 0, len, 0);
}

/* Every wake-up costs the emulation thread time, so samples gather up to a
   quarter of a block, except shortly before the block's end, where the
   emulation thread is going to wait for them. */
void
snd_worker_advance(snd_worker_t *w, const int pos)
{
    const int step = pos - w->last_pos;

    w->last_pos = pos;
    if (((pos - w->wake_pos) < (w->block / 4)) && ((pos + 2 * step) < w->block) &&
        ((w->queued - w->wake_queued) < (SND_WORKER_RING / 4)))
        return;

    snd_worker_push(w, SND_CMD_RENDER, pos, 0, 0, 0, 1);
    w->wake_pos    = pos;
    w->wake_queued = w->queued;
}

void
snd_worker_sync(snd_worker_t *w, const int pos)
{
    w->block = pos;
    snd_worker_push(w, SND_CMD_RENDER, pos, 0, 0, 0, 1);
    snd_worker_wait(w, w->queued);
}

void
snd_worker_reset(snd_worker_t *w)
{
    snd_worker_push(w, SND_CMD_RESET, 0, 0, 0, 0, 1);
    w->last_pos = 0;
    w->wake_pos = 0;
}

snd_worker_t *
snd_worker_create_data(void *priv, snd_worker_render_t render, snd_worker_apply_t apply,
                       snd_worker_apply_data_t apply_data, uint32_t data_size)
{
    snd_worker_t *w = (snd_worker_t *) calloc(1, sizeof(snd_worker_t));

    w->priv       = priv;
    w->render     = render;
    w->apply      = apply;
    w->apply_data = apply_data;
    if (apply_data != NULL) {
        w->data      = (uint8_t *) malloc(data_size);
        w->data_size = data_size;
    }
    w->work_ev = thread_create_event();
    w->done_ev = thread_create_event();
    w->thread  = thread_create_named(snd_worker_thread, w, "snd_worker");

    return w;
}

snd_worker_t *
snd_worker_create(void *priv, snd_worker_render_t render, snd_worker_apply_t apply)
{
    return snd_worker_create_data(priv, render, apply, NULL, 0);
}

void
snd_worker_close(snd_worker_t *w)
{
    if (w == NULL)
        return;

    snd_worker_push(w, SND_CMD_QUIT, 0, 0, 0, 0, 1);
    thread_wait(w->thread);
    thread_destroy_event(w->work_ev);
    thread_destroy_event(w->done_ev);
    free(w->data);
    free(w);
}
