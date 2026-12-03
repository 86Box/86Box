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
 *          A single-producer ring of commands: the emulation thread queues
 *          them, the worker runs them in order. Waiting uses the reset,
 *          check again, wait pattern, which works with manual and auto
 *          reset events alike.
 */
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/thread.h>
#include <86box/snd_fm_worker.h>

#define FM_WORKER_RING 4096 /* Commands, a power of two. */
#define FM_WORKER_MASK (FM_WORKER_RING - 1)

enum {
    FM_CMD_RENDER = 0,
    FM_CMD_WRITE,
    FM_CMD_RESET,
    FM_CMD_QUIT
};

typedef struct fm_cmd_t {
    uint8_t  type;
    uint8_t  val;
    int32_t  pos;
    uint32_t addr;
} fm_cmd_t;

struct fm_worker_t {
    fm_cmd_t ring[FM_WORKER_RING];

    atomic_uint head;     /* Commands queued, written by the emulation thread. */
    atomic_uint tail;     /* Commands done, written by the worker. */
    atomic_int  sleeping; /* The worker waits for commands. */
    atomic_int  waiting;  /* The emulation thread waits for the worker. */
    uint32_t    queued;   /* The emulation thread's copy of head. */

    void              *priv;
    fm_worker_render_t render;
    fm_worker_apply_t  apply;
    int                wpos; /* Rendered position in the block, worker only. */

    event_t  *work_ev;
    event_t  *done_ev;
    thread_t *thread;
};

static void
fm_worker_thread(void *param)
{
    fm_worker_t *w    = (fm_worker_t *) param;
    uint32_t     tail = atomic_load_explicit(&w->tail, memory_order_relaxed);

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
            const fm_cmd_t *cmd = &w->ring[tail & FM_WORKER_MASK];

            switch (cmd->type) {
                case FM_CMD_RENDER:
                case FM_CMD_WRITE:
                    if (cmd->pos > w->wpos) {
                        w->render(w->priv, w->wpos, cmd->pos);
                        w->wpos = cmd->pos;
                    }
                    if (cmd->type == FM_CMD_WRITE)
                        w->apply(w->priv, cmd->addr, cmd->val);
                    break;

                case FM_CMD_RESET:
                    w->wpos = 0;
                    break;

                case FM_CMD_QUIT:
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
fm_worker_wait(fm_worker_t *w, const uint32_t target)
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
fm_worker_push(fm_worker_t *w, const uint8_t type, const int pos, const uint32_t addr, const uint8_t val,
               const int wake)
{
    const uint32_t head = w->queued;
    fm_cmd_t      *cmd;

    /* Full: wait for the worker to free a slot. */
    if ((head - atomic_load_explicit(&w->tail, memory_order_acquire)) >= FM_WORKER_RING)
        fm_worker_wait(w, head - FM_WORKER_RING + 1);

    cmd       = &w->ring[head & FM_WORKER_MASK];
    cmd->type = type;
    cmd->val  = val;
    cmd->addr = addr;
    cmd->pos  = pos;

    w->queued = head + 1;
    atomic_store(&w->head, head + 1);
    if (wake && atomic_load(&w->sleeping))
        thread_set_event(w->work_ev);
}

/* Writes only queue: the next advance, sync or wait wakes the worker. */
void
fm_worker_write(fm_worker_t *w, const int pos, const uint32_t addr, const uint8_t val)
{
    fm_worker_push(w, FM_CMD_WRITE, pos, addr, val, 0);
}

void
fm_worker_advance(fm_worker_t *w, const int pos)
{
    fm_worker_push(w, FM_CMD_RENDER, pos, 0, 0, 1);
}

void
fm_worker_sync(fm_worker_t *w, const int pos)
{
    fm_worker_push(w, FM_CMD_RENDER, pos, 0, 0, 1);
    fm_worker_wait(w, w->queued);
}

void
fm_worker_reset(fm_worker_t *w)
{
    fm_worker_push(w, FM_CMD_RESET, 0, 0, 0, 1);
}

fm_worker_t *
fm_worker_create(void *priv, fm_worker_render_t render, fm_worker_apply_t apply)
{
    fm_worker_t *w = (fm_worker_t *) calloc(1, sizeof(fm_worker_t));

    w->priv    = priv;
    w->render  = render;
    w->apply   = apply;
    w->work_ev = thread_create_event();
    w->done_ev = thread_create_event();
    w->thread  = thread_create_named(fm_worker_thread, w, "fm_worker");

    return w;
}

void
fm_worker_close(fm_worker_t *w)
{
    if (w == NULL)
        return;

    fm_worker_push(w, FM_CMD_QUIT, 0, 0, 0, 1);
    thread_wait(w->thread);
    thread_destroy_event(w->work_ev);
    thread_destroy_event(w->done_ev);
    free(w);
}
