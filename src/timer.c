#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include <86box/timer.h>
#include <86box/nv/vid_nv_rivatimer.h>

uint64_t TIMER_USEC;
uint64_t timer_target;

/* The due time of the timer whose callback is running, in 32:32 format. */
int       timer_cb_active = 0;
uint128_t timer_cb_ts     = 0;

/* Enabled timers are stored in a contiguous binary min-heap keyed by
   (ts_integer, ts_frac, seq), preserving exact FIFO tie-breaking for
   equal timestamps (matching TIMER_LESS_THAN) in O(log n) L1-resident ops. */
#define TIMER_HEAP_STATIC_CAP 256

typedef struct timer_heap_entry_t {
    uint64_t    ts_integer;
    uint64_t    seq;
    pc_timer_t *timer;
    uint32_t    ts_frac;
} timer_heap_entry_t;

static timer_heap_entry_t  timer_heap_static[TIMER_HEAP_STATIC_CAP];
static timer_heap_entry_t *timer_heap     = timer_heap_static;
static uint32_t            timer_heap_len = 0;
static uint32_t            timer_heap_cap = TIMER_HEAP_STATIC_CAP;
static uint64_t            timer_seq      = 0;

pc_timer_t *timer_head = NULL;

/* Are we initialized? */
int timer_inited = 0;

static void timer_advance_ex(pc_timer_t *timer, int start);

static __inline int
timer_heap_less(const timer_heap_entry_t *a, const timer_heap_entry_t *b)
{
    const int64_t diff = (int64_t) (a->ts_integer - b->ts_integer);

    if (diff != 0)
        return diff < 0;
    if (a->ts_frac != b->ts_frac)
        return a->ts_frac < b->ts_frac;
    return a->seq < b->seq;
}

static void
timer_heap_grow(void)
{
    const uint32_t      new_cap = timer_heap_cap * 2;
    timer_heap_entry_t *new_buf;

    if (timer_heap == timer_heap_static) {
        new_buf = (timer_heap_entry_t *) malloc(sizeof(timer_heap_entry_t) * new_cap);
        if (!new_buf)
            fatal("timer_heap_grow: out of memory\n");
        memcpy(new_buf, timer_heap_static, sizeof(timer_heap_entry_t) * timer_heap_len);
    } else {
        new_buf = (timer_heap_entry_t *) realloc(timer_heap, sizeof(timer_heap_entry_t) * new_cap);
        if (!new_buf)
            fatal("timer_heap_grow: out of memory\n");
    }
    timer_heap     = new_buf;
    timer_heap_cap = new_cap;
}

static __inline void
timer_heap_sift_up(uint32_t idx)
{
    const timer_heap_entry_t entry = timer_heap[idx];

    while (idx > 0) {
        const uint32_t parent = (idx - 1) >> 1;

        if (!timer_heap_less(&entry, &timer_heap[parent]))
            break;
        timer_heap[idx]                 = timer_heap[parent];
        timer_heap[idx].timer->heap_pos = idx + 1;
        idx                             = parent;
    }
    timer_heap[idx]       = entry;
    entry.timer->heap_pos = idx + 1;
}

static __inline void
timer_heap_sift_down(uint32_t idx)
{
    const timer_heap_entry_t entry = timer_heap[idx];
    const uint32_t           len   = timer_heap_len;

    while (1) {
        const uint32_t left  = (idx << 1) + 1;
        const uint32_t right = left + 1;
        uint32_t       best  = idx;

        if (left >= len)
            break;
        if (timer_heap_less(&timer_heap[left], &entry))
            best = left;
        if ((right < len) && timer_heap_less(&timer_heap[right], (best == idx) ? &entry : &timer_heap[best]))
            best = right;
        if (best == idx)
            break;
        timer_heap[idx]                 = timer_heap[best];
        timer_heap[idx].timer->heap_pos = idx + 1;
        idx                             = best;
    }
    timer_heap[idx]       = entry;
    entry.timer->heap_pos = idx + 1;
}

void
timer_enable(pc_timer_t *timer)
{
    uint32_t idx;

    if (timer->flags & TIMER_ENABLED)
        timer_disable(timer);

    if (timer->heap_pos || timer->next || timer->prev)
        fatal("timer_enable - timer->next\n");

    timer->flags |= TIMER_ENABLED;

    if (UNLIKELY(timer_heap_len == timer_heap_cap))
        timer_heap_grow();

    idx                  = timer_heap_len++;
    timer_heap[idx].ts_integer = timer->ts_integer;
    timer_heap[idx].seq        = ++timer_seq;
    timer_heap[idx].timer      = timer;
    timer_heap[idx].ts_frac    = timer->ts_frac;
    timer_heap_sift_up(idx);

    if (timer->heap_pos == 1) {
        timer_head   = timer;
        timer_target = timer->ts_integer;
    }
}

void
timer_disable(pc_timer_t *timer)
{
    uint32_t idx;

    if (!timer_inited || (timer == NULL) || !(timer->flags & TIMER_ENABLED))
        return;

    if (!timer->heap_pos || (timer->heap_pos > timer_heap_len) || (timer_heap[timer->heap_pos - 1].timer != timer))
        fatal("timer_disable(): Attempting to disable an isolated "
              "non-head timer incorrectly marked as enabled\n");

    timer->flags &= ~TIMER_ENABLED;
    timer->in_callback = 0;

    idx             = timer->heap_pos - 1;
    timer->heap_pos = 0;
    timer->prev     = timer->next = NULL;

    timer_heap_len--;
    if (idx < timer_heap_len) {
        timer_heap[idx]                 = timer_heap[timer_heap_len];
        timer_heap[idx].timer->heap_pos = idx + 1;
        if ((idx > 0) && timer_heap_less(&timer_heap[idx], &timer_heap[(idx - 1) >> 1]))
            timer_heap_sift_up(idx);
        else
            timer_heap_sift_down(idx);
    }

    timer_head = timer_heap_len ? timer_heap[0].timer : NULL;
    if (timer_heap_len && (idx == 0))
        timer_target = timer_heap[0].ts_integer;
}

static void
timer_remove_head(void)
{
    if (timer_heap_len) {
        pc_timer_t *timer = timer_heap[0].timer;

        timer->heap_pos = 0;
        timer->next     = timer->prev = NULL;
        timer->flags &= ~TIMER_ENABLED;

        timer_heap_len--;
        if (timer_heap_len) {
            timer_heap[0]                 = timer_heap[timer_heap_len];
            timer_heap[0].timer->heap_pos = 1;
            timer_heap_sift_down(0);
            timer_head = timer_heap[0].timer;
        } else {
            timer_head = NULL;
        }
    }
}

void
timer_process(void)
{
    if (!timer_heap_len)
        return;

    vga_window_drop();

    while (timer_heap_len) {
        if ((int64_t) (timer_heap[0].ts_integer - (uint64_t) tsc) > 0)
            break;

        pc_timer_t *timer = timer_heap[0].timer;

        timer_remove_head();

        if (timer->flags & TIMER_SPLIT)
            timer_advance_ex(timer, 0);   /* We're splitting a > 1 s period into
                                             multiple <= 1 s periods. */
        else if (timer->callback != NULL) {
            /*
               Make sure it's not NULL, so that we can
               have a NULL callback when no operation
               is needed.
             */
            const int       was_active = timer_cb_active;
            const uint128_t was_ts     = timer_cb_ts;

            timer_cb_active    = 1;
            timer_cb_ts        = ((uint128_t) timer->ts_integer << 32) | timer->ts_frac;
            timer->in_callback = 1;
            timer->callback(timer->priv);
            timer->in_callback = 0;
            timer_cb_active    = was_active;
            timer_cb_ts        = was_ts;
        }
    }

    if (timer_heap_len)
        timer_target = timer_heap[0].ts_integer;
}

void
timer_close(void)
{
    /* Clear all enabled timers so structs are left clean and detached. */
    for (uint32_t i = 0; i < timer_heap_len; i++) {
        pc_timer_t *t = timer_heap[i].timer;

        t->prev = t->next = NULL;
        t->heap_pos       = 0;
        t->flags &= ~(TIMER_ENABLED | TIMER_SPLIT);
        t->in_callback = 0;
        t->period      = 0.0;
    }

    if (timer_heap != timer_heap_static) {
        free(timer_heap);
        timer_heap     = timer_heap_static;
        timer_heap_cap = TIMER_HEAP_STATIC_CAP;
    }
    timer_heap_len = 0;
    timer_seq      = 0;
    timer_head     = NULL;
    timer_target   = 0;
    timer_inited   = 0;
}

void
timer_init(void)
{
    timer_target = 0ULL;
    tsc          = 0;

    /* Initialise the CPU-independent timer */
    rivatimer_init();

    timer_inited = 1;
}

void
timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer)
{
    memset(timer, 0, sizeof(pc_timer_t));

    timer->callback    = callback;
    timer->in_callback = 0;
    timer->priv        = priv;
    timer->flags       = 0;
    timer->prev        = timer->next = NULL;
    if (start_timer)
        timer_set_delay_u64(timer, 0);
}

/* The API for big timer periods starts here. */
void
timer_stop(pc_timer_t *timer)
{
    if (!timer_inited || (timer == NULL))
        return;

    timer->period = 0.0;
    if (timer->flags & TIMER_ENABLED)
        timer_disable(timer);
    timer->flags &= ~TIMER_SPLIT;
    timer->in_callback = 0;
}

static void
timer_do_period(pc_timer_t *timer, uint64_t period, int start)
{
    if (!timer_inited || (timer == NULL))
        return;

    if (start)
        timer_set_delay_u64(timer, period);
    else
        timer_advance_u64(timer, period);
}

static void
timer_advance_ex(pc_timer_t *timer, int start)
{
    if (!timer_inited || (timer == NULL))
        return;

    if (timer->period > MAX_USEC) {
        timer_do_period(timer, MAX_USEC64 * TIMER_USEC, start);
        timer->period -= MAX_USEC;
        timer->flags |= TIMER_SPLIT;
    } else {
        if (timer->period > 0.0)
            timer_do_period(timer, (uint64_t) (timer->period * ((double) TIMER_USEC)), start);
        else
            timer_disable(timer);
        timer->period = 0.0;
        timer->flags &= ~TIMER_SPLIT;
    }
}

static void
timer_on(pc_timer_t *timer, double period, int start)
{
    if (!timer_inited || (timer == NULL))
        return;

    timer->period = period;
    timer_advance_ex(timer, start);
}

void
timer_on_auto(pc_timer_t *timer, double period)
{
    if (!timer_inited || (timer == NULL))
        return;

    if (period > 0.0)
        /* If the timer is in the callback, signal that, so that timer_advance_u64()
           is used instead of timer_set_delay_u64(). */
        timer_on(timer, period, (timer->period <= 0.0) && !timer->in_callback);
    else
        timer_stop(timer);
}

void
timer_set_new_tsc(uint64_t new_tsc)
{
    pc_timer_t *timer = NULL;
    /* Run timers already expired. */
#ifdef USE_DYNAREC
    if (cpu_use_dynarec) {
        update_tsc();
        update_tsc_write(new_tsc);
    }
#endif

    if (!timer_heap_len) {
        tsc = new_tsc;
        return;
    }

    const int64_t delta = (int64_t) (new_tsc - (uint64_t) tsc);

    for (uint32_t i = 0; i < timer_heap_len; i++) {
        timer                    = timer_heap[i].timer;
        timer->ts_integer       += (uint64_t) delta;
        timer_heap[i].ts_integer = timer->ts_integer;
    }
    timer_target = timer_heap[0].ts_integer;

    tsc = new_tsc;
}
