/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Robotron ASK (Adapter fuer serielle Kommunikation), the serial
 *          adapter of the EC 1834, after "Personalcomputer EC 1834",
 *          section 4.6.
 *
 *          A UA 8560 D (Z80 SIO) with two channels, a KR580WI53 (8253) that
 *          makes their bit rates and a KR580WW55A (8255) for the modem lines
 *          the SIO has no pins for. As the primary adapter it is at 3E0h
 *          with IRQ 4, as the secondary one at 2E0h with IRQ 3.
 *
 *          It is not compatible with the 8250 of a PC. Accesses to the
 *          8250's addresses cause an NMI on the EC 1834, and DCP's ASKORG
 *          does the same thing with the ASK instead.
 *
 *          The BSC and SDLC modes (switches S9 and S10) are not emulated.
 *
 * Authors: Falk Ahlendorf
 *
 *          Copyright 2026 Falk Ahlendorf.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/ec1834.h>
#include <86box/io.h>
#include <86box/pic.h>
#include <86box/plat_unused.h>
#include <86box/ppi.h>
#include <86box/char.h>
#include <86box/serial.h>
#include <86box/z80sio.h>

#define ASK_PRIMARY   0x01
#define ASK_SECONDARY 0x02

/* 8255, port A: the modem lines are the TTL levels, so 0 is on. */
#define PA_RIA_N      0x01
#define PA_DCDA_N     0x02
#define PA_TXC        0x04
#define PA_CTSA_N     0x08
#define PA_RXC        0x10
#define PA_DSRA_N     0x20
#define PA_OUT2       0x40
#define PA_OUT1       0x80
/* Port B */
#define PB_DCDA_N     0x01 /* test mode */
#define PB_RIA_N      0x02 /* test mode */
#define PB_SIO_RESET  0x10
#define PB_GATE2      0x20
#define PB_GATE1      0x40
/* Port C */
#define PC_CLK_INT    0x01
#define PC_TEST       0x04
#define PC_IRQ_OFF    0x08
#define PC_RXDA       0x10
#define PC_OUT0       0x20
#define PC_DSRB_N     0x40

/* The counters run at up to 600 kHz as rate generators, so their state is
   calculated when it is needed instead of being timed. */
typedef struct ask_ctr_t {
    uint8_t  ctrl;
    uint8_t  gate;
    uint8_t  running;
    uint8_t  write_high; /* the high byte is next */
    uint8_t  read_high;
    uint8_t  latched;
    uint16_t load;
    uint16_t latch;
    uint64_t start; /* tsc */
} ask_ctr_t;

typedef struct ask_adapter_t {
    uint16_t  base;
    uint8_t   irq;
    uint8_t   int_level;
    uint8_t   irq_level;
    uint8_t   pb;
    uint8_t   pc;
    int       com; /* COM port of channel A, B follows */
    double    clock;
    ask_ctr_t ctr[3];
    i8255_t  *ppi;
    z80sio_t *sio;
} ask_adapter_t;

typedef struct ask_t {
    ask_adapter_t adapter[2];
} ask_t;

/*
 * KR580WI53
 */

static int
ctr_mode(const ask_ctr_t *ctr)
{
    const int mode = (ctr->ctrl >> 1) & 7;

    return (mode > 5) ? (mode & 3) : mode;
}

static uint32_t
ctr_period(const ask_ctr_t *ctr)
{
    uint32_t val = ctr->load;

    if (ctr->ctrl & 1) {
        val = (val >> 12) * 1000 + ((val >> 8) & 15) * 100 + ((val >> 4) & 15) * 10 + (val & 15);
        return val ? val : 10000;
    }

    return val ? val : 65536;
}

static uint64_t
ctr_elapsed(const ask_adapter_t *dev, const ask_ctr_t *ctr)
{
    /* TIMER_USEC is tsc ticks per microsecond in 32.32 fixed point. */
    const double us = (double) (tsc - ctr->start) * 4294967296.0 / (double) TIMER_USEC;

    return (uint64_t) (us * dev->clock / 1000000.0);
}

static uint16_t
ctr_value(const ask_adapter_t *dev, const ask_ctr_t *ctr)
{
    const uint32_t period = ctr_period(ctr);
    const uint32_t limit  = (ctr->ctrl & 1) ? 10000 : 65536;
    uint64_t       ticks;
    uint32_t       val;

    if (!ctr->running || !ctr->gate)
        return ctr->load;

    ticks = ctr_elapsed(dev, ctr);
    switch (ctr_mode(ctr)) {
        case 2:
            val = period - (uint32_t) (ticks % period);
            break;
        case 3: /* counts down in twos, twice per period */
            val = period - (uint32_t) ((ticks * 2) % period);
            break;
        default:
            val = (uint32_t) (((uint64_t) period + limit - (ticks % limit)) % limit);
            break;
    }

    val %= limit;
    if (ctr->ctrl & 1)
        val = ((val / 1000) << 12) | (((val / 100) % 10) << 8) | (((val / 10) % 10) << 4) | (val % 10);

    return (uint16_t) val;
}

static int
ctr_out(const ask_adapter_t *dev, const ask_ctr_t *ctr)
{
    const uint32_t period = ctr_period(ctr);
    const int      mode   = ctr_mode(ctr);
    uint64_t       ticks;

    if (!ctr->running || !ctr->gate)
        return mode != 0;

    ticks = ctr_elapsed(dev, ctr);
    switch (mode) {
        case 0:
            return ticks >= period;
        case 2:
            return (ticks % period) != (period - 1);
        case 3:
            return (ticks % period) < ((period + 1) / 2);
        default:
            return 1;
    }
}

static double
ctr_rate(const ask_adapter_t *dev, const ask_ctr_t *ctr)
{
    const int mode = ctr_mode(ctr);

    if (!ctr->running || !ctr->gate || ((mode != 2) && (mode != 3)))
        return 0.0;

    return dev->clock / (double) ctr_period(ctr);
}

/* Channel A uses OUT0 or the clocks from the modem, which nothing here
   provides, channel B always uses OUT1. */
static void
clocks_update(ask_adapter_t *dev)
{
    z80sio_set_clock(dev->sio, Z80SIO_CH_A, (dev->pc & PC_CLK_INT) ? ctr_rate(dev, &dev->ctr[0]) : 0.0);
    z80sio_set_clock(dev->sio, Z80SIO_CH_B, ctr_rate(dev, &dev->ctr[1]));
}

static void
ctr_set_gate(ask_ctr_t *ctr, int gate)
{
    if (gate && !ctr->gate)
        ctr->start = tsc;
    ctr->gate = !!gate;
}

static void
pit_write(ask_adapter_t *dev, int reg, uint8_t val)
{
    ask_ctr_t *ctr;
    int        access;

    if (reg == 3) {
        if ((val >> 6) == 3)
            return;
        ctr = &dev->ctr[val >> 6];
        if (!(val & 0x30)) {
            if (!ctr->latched) {
                ctr->latch   = ctr_value(dev, ctr);
                ctr->latched = 1;
            }
            return;
        }
        ctr->ctrl       = val & 0x3f;
        ctr->running    = 0;
        ctr->write_high = 0;
        ctr->read_high  = 0;
        ctr->latched    = 0;
    } else {
        ctr    = &dev->ctr[reg];
        access = (ctr->ctrl >> 4) & 3;

        if (access == 2)
            ctr->load = val << 8;
        else if (access == 1)
            ctr->load = val;
        else if (ctr->write_high) {
            ctr->load       = (ctr->load & 0x00ff) | (val << 8);
            ctr->write_high = 0;
        } else {
            ctr->load       = (ctr->load & 0xff00) | val;
            ctr->write_high = 1;
            return;
        }
        ctr->start   = tsc;
        ctr->running = 1;
    }

    clocks_update(dev);
}

static uint8_t
pit_read(ask_adapter_t *dev, int reg)
{
    ask_ctr_t *ctr;
    uint16_t   val;
    int        access;
    int        high;

    if (reg == 3)
        return 0xff;

    ctr    = &dev->ctr[reg];
    access = (ctr->ctrl >> 4) & 3;
    val    = ctr->latched ? ctr->latch : ctr_value(dev, ctr);
    high   = (access == 2) || ((access == 3) && ctr->read_high);

    if (access == 3)
        ctr->read_high = !ctr->read_high;
    if ((access != 3) || high)
        ctr->latched = 0;

    return high ? (val >> 8) : (val & 0xff);
}

/*
 * KR580WW55A and interrupts
 */

static void
irq_update(ask_adapter_t *dev)
{
    const uint8_t level = dev->int_level && !(dev->pc & PC_IRQ_OFF);

    if (level == dev->irq_level)
        return;

    dev->irq_level = level;
    if (level)
        picint(1 << dev->irq);
    else
        picintc(1 << dev->irq);
}

static void
sio_int(void *priv, int level)
{
    ask_adapter_t *dev = (ask_adapter_t *) priv;

    dev->int_level = level;
    irq_update(dev);
}

static uint8_t
ppi_read_a(void *priv)
{
    ask_adapter_t *dev   = (ask_adapter_t *) priv;
    const uint32_t modem = z80sio_get_modem(dev->sio, Z80SIO_CH_A);
    uint8_t        ret   = PA_TXC | PA_RXC;

    if (!(modem & CHAR_COM_RI))
        ret |= PA_RIA_N;
    if (!(modem & CHAR_COM_DCD))
        ret |= PA_DCDA_N;
    if (!(modem & CHAR_COM_CTS))
        ret |= PA_CTSA_N;
    if (!(modem & CHAR_COM_DSR))
        ret |= PA_DSRA_N;
    if (ctr_out(dev, &dev->ctr[1]))
        ret |= PA_OUT1;
    if (ctr_out(dev, &dev->ctr[2]))
        ret |= PA_OUT2;

    return ret;
}

static uint8_t
ppi_read_c(void *priv)
{
    ask_adapter_t *dev = (ask_adapter_t *) priv;
    uint8_t        ret = PC_RXDA;

    if (ctr_out(dev, &dev->ctr[0]))
        ret |= PC_OUT0;
    if (!(z80sio_get_modem(dev->sio, Z80SIO_CH_B) & CHAR_COM_DSR))
        ret |= PC_DSRB_N;

    return ret;
}

static void
loopback_update(ask_adapter_t *dev)
{
    uint32_t lines = 0;

    if (!(dev->pb & PB_DCDA_N))
        lines |= CHAR_COM_DCD;
    if (!(dev->pb & PB_RIA_N))
        lines |= CHAR_COM_RI;

    z80sio_set_loopback(dev->sio, dev->pc & PC_TEST, lines, 0);
}

static void
ppi_write_b(uint8_t val, void *priv)
{
    ask_adapter_t *dev = (ask_adapter_t *) priv;
    const uint8_t  old = dev->pb;

    dev->pb = val;

    if ((val & PB_SIO_RESET) && !(old & PB_SIO_RESET))
        z80sio_reset(dev->sio);
    if ((val ^ old) & (PB_GATE1 | PB_GATE2)) {
        ctr_set_gate(&dev->ctr[1], val & PB_GATE1);
        ctr_set_gate(&dev->ctr[2], val & PB_GATE2);
        clocks_update(dev);
    }
    loopback_update(dev);
}

static void
ppi_write_c(uint8_t val, void *priv)
{
    ask_adapter_t *dev = (ask_adapter_t *) priv;

    dev->pc = val;

    clocks_update(dev);
    loopback_update(dev);
    irq_update(dev);
}

/*
 * Adapter
 */

static uint8_t
ask_read(uint16_t port, void *priv)
{
    ask_adapter_t *dev = (ask_adapter_t *) priv;
    const uint8_t  reg = port & 15;

    if (reg == 12)
        return (dev->pb & PB_SIO_RESET) ? 0xff : z80sio_iack(dev->sio);
    if (reg >= 8)
        return i8255_read(dev->ppi, reg & 3);
    if (reg >= 4)
        return pit_read(dev, reg & 3);

    return (dev->pb & PB_SIO_RESET) ? 0xff : z80sio_read(dev->sio, reg & 1, reg >> 1);
}

static void
ask_write(uint16_t port, uint8_t val, void *priv)
{
    ask_adapter_t *dev = (ask_adapter_t *) priv;
    const uint8_t  reg = port & 15;

    if (reg >= 12)
        return;
    if (reg >= 8)
        i8255_write(dev->ppi, reg & 3, val);
    else if (reg >= 4)
        pit_write(dev, reg & 3, val);
    else if (!(dev->pb & PB_SIO_RESET))
        z80sio_write(dev->sio, reg & 1, reg >> 1, val);
}

static void
ask_adapter_init(ask_adapter_t *dev, int secondary)
{
    dev->base = secondary ? 0x02e0 : 0x03e0;
    dev->irq  = secondary ? 3 : 4;
    dev->com  = secondary ? 2 : 0;

    dev->ctr[0].gate = 1;

    dev->sio = (z80sio_t *) device_add_inst(&z80sio_device, secondary + 1);
    z80sio_set_int_callback(dev->sio, sio_int, dev);

    dev->ppi = (i8255_t *) device_add_inst(&i8255_device, secondary + 2);
    i8255_set_priv(dev->ppi, dev);
    i8255_set_in(dev->ppi, I8255_PORT_A, ppi_read_a);
    i8255_set_in(dev->ppi, I8255_PORT_C, ppi_read_c);
    i8255_set_out(dev->ppi, I8255_PORT_B, ppi_write_b);
    i8255_set_out(dev->ppi, I8255_PORT_C, ppi_write_c);

    io_sethandler(dev->base, 13, ask_read, NULL, NULL, ask_write, NULL, NULL, dev);

    /* The counters get the bus clock OSC / 8. */
    dev->clock = ec1834_iochck_range(0x02f8, 0) ? (EC1834_CPU_CLOCK * 3 / 8.0) : (14318184.0 / 8.0);

    for (int i = 0; i < 2; i++) {
        if (((dev->com + i) < SERIAL_MAX) && com_ports[dev->com + i].enabled)
            com_ports[dev->com + i].ep = z80sio_endpoint(dev->sio, i);
    }
}

static void
ask_adapter_reset(ask_adapter_t *dev)
{
    if (!dev->base)
        return;

    /* All ports become inputs. Their lines float high: test mode, interrupt
       off, SIO in reset. */
    i8255_reset(dev->ppi);
    z80sio_reset(dev->sio);
}

static void
ask_reset(void *priv)
{
    ask_t *dev = (ask_t *) priv;

    ask_adapter_reset(&dev->adapter[0]);
    ask_adapter_reset(&dev->adapter[1]);
}

static void *
ask_init(UNUSED(const device_t *info))
{
    ask_t    *dev      = (ask_t *) calloc(1, sizeof(ask_t));
    const int adapters = device_get_config_int("adapters");

    if (adapters & ASK_PRIMARY)
        ask_adapter_init(&dev->adapter[0], 0);
    if (adapters & ASK_SECONDARY)
        ask_adapter_init(&dev->adapter[1], 1);

    /* Section 4.6.1 gives 2F8h to the secondary adapter only, but the port
       map (table 3.1) lists both ranges for the primary one, and ASKORG
       needs that to make a COM2 out of its channel B. */
    if (adapters & ASK_PRIMARY)
        ec1834_iochck_range(0x03f8, 8);
    ec1834_iochck_range(0x02f8, 8);

    ask_reset(dev);

    return dev;
}

static void
ask_close(void *priv)
{
    ask_t *dev = (ask_t *) priv;

    for (int i = 0; i < 2; i++) {
        ask_adapter_t *adapter = &dev->adapter[i];

        if (!adapter->base)
            continue;
        if (adapter->irq_level)
            picintc(1 << adapter->irq);
        for (int j = adapter->com; j < (adapter->com + 2); j++) {
            if ((j < SERIAL_MAX) && (com_ports[j].ep == z80sio_endpoint(adapter->sio, j & 1)))
                com_ports[j].ep = NULL;
        }
    }

    free(dev);
}

// clang-format off
static const device_config_t ask_config[] = {
    {
        .name           = "adapters",
        .description    = "Adapters",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = ASK_PRIMARY,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Primary (COM1, COM2)",   .value = ASK_PRIMARY                 },
            { .description = "Secondary (COM3, COM4)", .value = ASK_SECONDARY               },
            { .description = "Both",                   .value = ASK_PRIMARY | ASK_SECONDARY },
            { .description = ""                                                             }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t robotron_ask_device = {
    .name          = "Robotron EC 1834 ASK (K8075.10)",
    .internal_name = "robotron_ask",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = ask_init,
    .close         = ask_close,
    .reset         = ask_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = ask_config
};
