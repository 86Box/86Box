/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          8018x peripherals - the peripheral part of the 80186/80188;
 *          the CPU core itself is in 808x.c.
 *
 * Authors: WNT50
 *
 *          Copyright 2026 WNT50.
 */
#ifndef EMU_I8018X_H
#define EMU_I8018X_H

struct i8018x_pcb_t;
struct x86_cpu_t;
typedef int (*ext_ack_t)(void *priv);

/* Optional bus/clock callbacks for standalone 80186 PCB instances
   (e.g., DECtalk PC). NULL fields fall back to the host system bus. */
typedef struct i8018x_pcb_bus_t {
    void     *priv;
    uint8_t  (*mem_readb)(uint32_t addr, void *priv);
    uint16_t (*mem_readw)(uint32_t addr, void *priv);
    void     (*mem_writeb)(uint32_t addr, uint8_t val, void *priv);
    void     (*mem_writew)(uint32_t addr, uint16_t val, void *priv);
    uint8_t  (*inb)(uint16_t port, void *priv);
    uint16_t (*inw)(uint16_t port, void *priv);
    void     (*outb)(uint16_t port, uint8_t val, void *priv);
    void     (*outw)(uint16_t port, uint16_t val, void *priv);
    uint64_t (*get_clock)(void *priv);
    uint32_t clocks_per_tick; /* 0 -> 12 (86Box system tsc rate) */
} i8018x_pcb_bus_t;

/* The controller a machine has brought up, NULL when there is none; the CPU
   core asks through this instead of waiting to be handed one. */
extern struct i8018x_pcb_t *i8018x_pcb_current;
extern const  device_t i8018x_pcb_device;
extern int    i8018x_pcb_cascade;

extern int  i8018x_pcb_icu_pending(void);
extern int  i8018x_pcb_icu_take(int *type);
extern int  i8018x_pcb_icu_acknowledge(struct i8018x_pcb_t *pcb);
extern void i8018x_pcb_icu_int(struct i8018x_pcb_t *pcb, int line, int level);
extern void i8018x_pcb_set_irq_map(struct i8018x_pcb_t *pcb, int pic_irq, int line);
extern void i8018x_pcb_set_dma_channels(struct i8018x_pcb_t *pcb, int dma0_ch, int dma1_ch);
extern void i8018x_pcb_set_ext_ack(struct i8018x_pcb_t *pcb, int line, ext_ack_t ack, void *priv);
extern void i8018x_pcb_set_timer_input(struct i8018x_pcb_t *pcb, int tmr, uint32_t cpu_clocks_per_event);

/* Standalone multi-instance API (does not touch i8018x_pcb_current or system IO). */
extern struct i8018x_pcb_t *i8018x_pcb_create_standalone(struct x86_cpu_t *cpu, const i8018x_pcb_bus_t *bus);
extern void                 i8018x_pcb_destroy_standalone(struct i8018x_pcb_t *pcb);
extern void                 i8018x_pcb_reset_dev(struct i8018x_pcb_t *pcb);
extern uint8_t              i8018x_pcb_read_b(struct i8018x_pcb_t *pcb, uint16_t port);
extern uint16_t             i8018x_pcb_read_w(struct i8018x_pcb_t *pcb, uint16_t port);
extern void                 i8018x_pcb_write_b(struct i8018x_pcb_t *pcb, uint16_t port, uint8_t val);
extern void                 i8018x_pcb_write_w(struct i8018x_pcb_t *pcb, uint16_t port, uint16_t val);
extern uint16_t             i8018x_pcb_get_base(const struct i8018x_pcb_t *pcb);
extern int                  i8018x_pcb_is_mem_mapped(const struct i8018x_pcb_t *pcb);
extern int                  i8018x_pcb_icu_pending_dev(struct i8018x_pcb_t *pcb);
extern int                  i8018x_pcb_icu_take_dev(struct i8018x_pcb_t *pcb, int *type);
extern void                 i8018x_pcb_dma_drq(struct i8018x_pcb_t *pcb, int ch, int level);

#endif /* EMU_I8018X_H */
