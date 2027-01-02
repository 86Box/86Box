/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Header of the implementation of the Intel 8253/8254
 *          Programmable Interval Timer.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2019-2020 Miran Grca.
 */
#ifndef EMU_PIT_H
#define EMU_PIT_H

#define NUM_COUNTERS 3

typedef struct ctr_t {
    uint8_t m;
    uint8_t ctrl;
    uint8_t read_status;
    uint8_t latch;
    uint8_t s1_det;
    uint8_t l_det;
    uint8_t bcd;
    uint8_t incomplete;
    uint8_t fast_mode;

    uint16_t rl;

    int rm;
    int wm;
    int gate;
    int out;
    int newcount;
    int clock;
    int using_timer;
    int latched;
    int state;
    int null_count;
    int do_read_status;
    int enable;

    union {
        int32_t count;
        struct {
            int32_t units     : 4;
            int32_t tens      : 4;
            int32_t hundreds  : 4;
            int32_t thousands : 4;
            int32_t myriads   : 4;
        };
    };

    uint32_t l;
    uint32_t lback;
    uint32_t lback2;

    /* The counter's own clock is the timer's divided by this: the ESC's
       fail-safe counter runs at OSC/48 beside counters at OSC/12. */
    int clock_div;
    int clock_phase;

    uint64_t sync_edge;     /* dev->total_edges when this counter was last synced */

    void (*load_func)(uint8_t new_m, int new_count);
    void (*out_func)(int new_out, int old_out, void *priv);
} ctr_t;

typedef struct PIT {
    pc_timer_t callback_timer;

    uint64_t total_edges;                 /* monotonic base half-clock edge counter */
    uint64_t scheduled_edges;             /* base half-clock edges between last sync and callback_timer */
    uint64_t half_const;                  /* pit_const >> 1 */
    uint64_t next_edge_int;               /* integer part of t_last + half_const */
    uint64_t cached_sched_int;            /* callback_timer.ts_integer when next_edge_int was synced */
    uint64_t next_out_edge[NUM_COUNTERS]; /* next base edge with non-deferred out_func (UINT64_MAX = never) */
    uint64_t refresh_next_edge;           /* next rising refresh edge for ctr 1 when refresh_at_mask == 2 (0 = unknown) */
    uint64_t max_batch_edges;             /* precomputed max edges per timer batch */
    uint64_t half_recip;                  /* precomputed reciprocal for exact division by half_const */
    uint64_t pit_const;

    uint32_t next_edge_frac;              /* fractional part of t_last + half_const */
    int      flags;
    int      clock;
    uint8_t  ctrl;
    uint8_t  half_shift;                  /* floor(log2(half_const)) */
    uint8_t  in_callback_step;            /* nonzero while pit_timer_over is delivering the due edge */
    uint8_t  half_const_pending;          /* callback_timer is pinned at 1 edge under an older pit_const */
    uint8_t  clock_base;                  /* XOR parity so base clock at edge E is (E ^ clock_base) & 1 */
    uint8_t  callback_idx;                /* counter index currently being delivered in pit_timer_over */
    uint8_t  refresh_at_mask;             /* bitmask of counters whose out_func == pit_refresh_timer_at */

    void *dev_priv;

    ctr_t counters[NUM_COUNTERS];
} pit_t;

extern pit_t *ext_pit;

enum {
    PIT_8253      = 0,
    PIT_8254      = 1,
    PIT_8253_FAST = 2,
    PIT_8254_FAST = 3
};

typedef struct pit_intf_t {
    uint8_t (*read)(uint16_t addr, void *priv);
    void (*write)(uint16_t addr, uint8_t val, void *priv);
    /* Gets a counter's count. */
    uint16_t (*get_count)(void *data, int counter_id);
    /* Gets a counter's out. */
    int  (*get_outlevel)(void *data, int counter_id);
    /* Sets a counter's GATE input. */
    void (*set_gate)(void *data, int counter_id, int gate);
    /* Sets if a counter's CLOCK input is from the timer or not - used by PCjr. */
    void (*set_using_timer)(void *data, int counter_id, int using_timer);
    /* Sets a counter's OUT output handler. */
    void (*set_out_func)(void *data, int counter_id, void (*func)(int new_out, int old_out, void *priv));
    /* Sets a counter's load count handler. */
    void (*set_load_func)(void *data, int counter_id, void (*func)(uint8_t new_m, int new_count));
    void (*ctr_clock)(void *data, int counter_id);
    void (*set_pit_const)(void *data, uint64_t pit_const);
    /* Divides one counter's clock input by a whole number, for a timer
       whose counters are not all clocked alike. */
    void (*set_clock_div)(void *data, int counter_id, int div);
    void *data;
} pit_intf_t;

extern pit_intf_t       pit_devs[2];
extern const pit_intf_t pit_classic_intf;

extern double SYSCLK;
extern double PCICLK;
extern double AGPCLK;

extern uint64_t PITCONST;
extern uint64_t PAS16CONST;
extern uint64_t PAS16CONST2;
extern uint64_t PASSCSICONST;
extern uint64_t ISACONST;
extern uint64_t CGACONST;
extern uint64_t MDACONST;
extern uint64_t HERCCONST;
extern uint64_t VGACONST1;
extern uint64_t VGACONST2;
extern uint64_t RTCCONST;

extern int refresh_at_enable;

extern void pit_refresh_sync(void);
extern void pit_set_refresh_at_enable(int enable);
extern void pit_restart_timer(pit_t *dev);

extern void pit_device_reset(pit_t *dev);

extern void pit_change_pas16_consts(double prescale);

extern void pit_set_pit_const(void *data, uint64_t pit_const);

extern void ctr_clock(void *data, int counter_id);

/* Sets a counter's CLOCK input. */
extern void pit_ctr_set_clock(ctr_t *ctr, int clock, void *priv);

extern void pit_ctr_set_gate(void *data, int counter_id, int gate);

extern void pit_ctr_set_out_func(void *data, int counter_id, void (*func)(int new_out, int old_out, void *priv));

extern void pit_ctr_set_using_timer(void *data, int counter_id, int using_timer);

extern pit_t *pit_common_init(int type, void (*out0)(int new_out, int old_out, void *priv), void (*out1)(int new_out, int old_out, void *priv));
extern pit_t *pit_ps2_init(int type);
/* The PS/2's watchdog, when that is what the second timer is: acknowledging
   IRQ 0 drops its gate. NULL on every other machine, where the second timer
   is something else -- the EISA fail-safe timer, for one. */
extern void  *pit_ps2_watchdog;
extern void   pit_reset(pit_t *dev);

extern void pit_irq0_timer_ps2(int new_out, int old_out, void *priv);

extern void pit_refresh_timer_xt(int new_out, int old_out, void *priv);
extern void pit_refresh_timer_at(int new_out, int old_out, void *priv);

extern void pit_speaker_timer(int new_out, int old_out, void *priv);

extern void pit_nmi_timer_ps2(int new_out, int old_out, void *priv);

extern void pit_set_clock(uint32_t clock);
extern void pit_handler(int set, uint16_t base, int size, void *priv);

extern uint8_t pit_read_reg(void *priv, uint8_t reg);
extern uint8_t pit_read_even(uint16_t addr, void *priv);
extern void    pit_write_even(uint16_t addr, uint8_t val, void *priv);

#ifdef EMU_DEVICE_H
extern const device_t i8253_device;
extern const device_t i8253_ext_io_device;
extern const device_t i8254_device;
extern const device_t i8254_sec_device;
extern const device_t i8254_ext_io_device;
extern const device_t i8254_ps2_device;
#endif

#endif /*EMU_PIT_H*/
