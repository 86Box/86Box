/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Mindset UPI-42 based keyboard controller emulation.
 *
 *          U17 is an 8049 whose firmware owns the host mailbox, the register
 *          file and clock, and the keyboard scanner's serial input. The board
 *          side supplies the keyboard wiring, the floppy completion line, the
 *          module-socket window control, and the INT3 output to the 80186 ICU.
 *
 * Authors: WNT50, <wnt2195@gmail.com>
 *
 *          Copyright 2026 WNT50.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/nvr.h>
#include <86box/rom.h>
#include <86box/upi42.h>
#include <86box/machine.h>
#include <86box/m_mindset.h>
#include <86box/plat_unused.h>

/* The system controller: U17 runs the mailbox protocol itself, with the register
   file living in its internal RAM (register N = RAM 20h+N, which the firmware builds
   with an ADD A,#20 before every indexed access). The ports below feed the core. */
#define KBC_MINDSET_ROM_FILE "roms/kbc/mindset/U17_253002-001.bin"
#define KBC_MINDSET_ROM_SIZE 2048
#define KBC_MINDSET_RAM_OFF  0x20 /* register N lives at RAM 20h+N */

/* The registers the firmware counts the time in, and some of the others. */
#define KBC_MINDSET_REGS        0x20
#define KBC_MINDSET_REG_STATUS  0x00
#define KBC_MINDSET_REG_SEC     0x02
#define KBC_MINDSET_REG_MIN     0x03
#define KBC_MINDSET_REG_HOUR    0x04
#define KBC_MINDSET_REG_WDAY    0x05 /* 1 to 7 */
#define KBC_MINDSET_REG_DAY     0x06
#define KBC_MINDSET_REG_MONTH   0x07
#define KBC_MINDSET_REG_YEAR    0x08 /* from 1900 */
#define KBC_MINDSET_REG_KEY     0x0c /* the last byte from the keyboard */
#define KBC_MINDSET_REG_CONFIG  0x1d

#define KBC_MINDSET_STATUS_OFF  0x08 /* power off at the end of the minute */
#define KBC_MINDSET_CONFIG_TV   0x10 /* television, not RGB monitor */
#define KBC_MINDSET_CONFIG_SET  0x20 /* the user has been through the screen */

#define KBC_MINDSET_P2_LED_YELLOW (1 << 0)
#define KBC_MINDSET_P2_LED_GREEN  (1 << 1)
#define KBC_MINDSET_P2_LED_RED    (1 << 2)

/* Where the firmware's main loop starts once it has cleared its RAM. */
#define KBC_MINDSET_MAIN_LOOP   0x100

/* The controller runs on its own crystal: the part MAME reports works out to
   7159091 Hz / 15, or 477272.7 machine cycles per second, which is 21/44 machine
   cycle per microsecond; the tsc rate comes from TIMER_USEC, so the conversion follows
   the CPU clock. The firmware is advanced on demand rather than by a periodic timer:
   the BIOS polls the mailbox within microseconds of posting a command, so a tick
   coarse enough to be cheap makes the controller look slow to the BIOS, while
   one fine enough to look right costs more than the emulation itself. */
#define KBC_MINDSET_CYC_PER_US 21
#define KBC_MINDSET_US_PER_CYC 44

/* One advancement slice. The keyboard scanner delivers its bytes 4 ms apart,
   and the BIOS has to run its INT3 -> int 9 -> register 8Ch chain between
   two of them; the controller's byte register is a single byte that the
   next frame overwrites. Advancing the controller pair at most one slice
   per call, with a timer carrying on the rest on the emulated clock, keeps
   those gaps real for the host instead of handing it a burst of bytes that
   overwrite each other. */
#define KBC_MINDSET_SLICE_US 500

struct kbc_mindset {
    upi42_t   *mcu;
    uint8_t    rom[KBC_MINDSET_ROM_SIZE];
    uint64_t   tsc;  /* emulated time the firmware has been run to */
    uint64_t   acc;  /* fractional machine cycles it is owed */
    uint8_t    idx;  /* register index latched from the index port */
    int        irq;  /* the firmware's INT pin, the other driver of INT3 */
    int        p27;  /* P2.7: the firmware drives INT3 low to signal */
    int        beep; /* P2.5: active-low beeper drive */

    pc_timer_t timer;     /* the on-demand advancement slice timer */
    pc_timer_t rtc_timer; /* the one-second tick */

    nvr_t nvr; /* the register file, while the emulator is closed */

    const kbc_mindset_hooks_t *hooks;
};

static int
mind_sysmcu_load(kbc_mindset_t *dev)
{
    FILE *fp = rom_fopen(KBC_MINDSET_ROM_FILE, "rb");

    if (fp == NULL)
        return 0;

    if (fread(dev->rom, 1, sizeof(dev->rom), fp) != sizeof(dev->rom)) {
        fclose(fp);
        return 0;
    }

    fclose(fp);
    return 1;
}

/* T0 is the keyboard scanner's serial line: the keyboard's 8749 drives it
   through P2.6, holding it low while it is idle and sending each byte as a
   low start bit, eight data bits and an even parity stop bit. The firmware's
   100h main loop and its 27Ah interrupt entry both branch on the pin, running
   the keyboard receiver (200h) while it is high and the host mailbox (278h)
   while it is low. */
static int
kbc_mindset_t0_in(void *priv)
{
    kbc_mindset_t *dev = priv;

    return ((dev != NULL) && (dev->hooks != NULL) &&
            (dev->hooks->kbd_t0 != NULL)) ? dev->hooks->kbd_t0() : 0;
}

/* T1 carries the controller's own completion latch. The firmware answers
   a read of register 2 with this pin (02A5h-02AAh), which is how the BIOS's
   floppy interrupt handler learns that the controller finished the operation. */
static int
kbc_mindset_t1_in(void *priv)
{
    kbc_mindset_t *dev = priv;

    return ((dev != NULL) && (dev->hooks != NULL) &&
            (dev->hooks->fdc_done != NULL)) ? dev->hooks->fdc_done() : 0;
}

/* P1 is the controller's input port. Its bit 7 is the GCP interrupt line,
   open-collector and pulled low while the GCP requests service. The BIOS's
   INT 0Fh handler reads register 0 (P1) to tell a GCP interrupt from the
   controller's own sources: bit 7 clear means the GCP raised the shared
   INT3 line and the handler must acknowledge it at port 8340h. */
static uint8_t
kbc_mindset_p1_in(void *priv)
{
    kbc_mindset_t *dev = priv;

    if ((dev != NULL) && (dev->hooks != NULL) && (dev->hooks->gcp_irq != NULL) &&
        dev->hooks->gcp_irq())
        return 0x7f;

    return 0xff;
}

/* The controller's INT3 output is P2.7, active low: the firmware clears it
   when a byte is waiting for the host and sets it again once the host has
   acknowledged. */
static void
kbc_mindset_update_int3(kbc_mindset_t *dev)
{
    int level = dev->p27 || dev->irq;

    if ((dev->hooks != NULL) && (dev->hooks->irq_out != NULL))
        dev->hooks->irq_out(level);
}

/* The firmware's INT pin output feeds the board's INT3 line. */
static void
kbc_mindset_irq_out(void *priv, int level)
{
    kbc_mindset_t *dev = priv;

    if (dev == NULL)
        return;

    dev->irq = level;
    kbc_mindset_update_int3(dev);
}

/* The firmware's P2 carries the three front LEDs in bits 0-2, the black-and-white
   television control in bit 4, the active-low beeper drive in bit 5, and the module
   sockets' mode in bit 6: low puts every socket's window into its ID mode, high
   gives them back to the modules. Bit 7 is the INT3 line, driven low while the
   firmware has something for the host. The BIOS sets and clears bit 6 around
   its scan for installed modules. */
static void
kbc_mindset_port_out(void *priv, int port, uint8_t val)
{
    kbc_mindset_t *dev = priv;
    int            beep;

    if ((dev == NULL) || (port != 2))
        return;

    if ((dev->hooks != NULL) && (dev->hooks->module_window_id != NULL))
        dev->hooks->module_window_id(!(val & 0x40));

    if ((dev->hooks != NULL) && (dev->hooks->front_leds != NULL))
        dev->hooks->front_leds(!(val & KBC_MINDSET_P2_LED_RED),
                               !(val & KBC_MINDSET_P2_LED_YELLOW),
                               !(val & KBC_MINDSET_P2_LED_GREEN));

    if ((dev->hooks != NULL) && (dev->hooks->display_bw != NULL))
        dev->hooks->display_bw(!!(val & 0x10));

    beep = !(val & 0x20);
    if (dev->beep != beep) {
        dev->beep = beep;
        if ((dev->hooks != NULL) && (dev->hooks->beeper != NULL))
            dev->hooks->beeper(beep);
    }

    if (dev->p27 != !(val & 0x80)) {
        dev->p27 = !(val & 0x80);
        kbc_mindset_update_int3(dev);
    }
}

static const upi42_hooks kbc_mindset_upi42_hooks = {
    .t0_in    = kbc_mindset_t0_in, /* held low: external interrupts are mailbox ones */
    .t1_in    = kbc_mindset_t1_in, /* the board's floppy-completion latch */
    .p1_in    = kbc_mindset_p1_in, /* bit 7 reflects the GCP interrupt line */
    .p2_in    = NULL,
    .port_out = kbc_mindset_port_out,
    .irq_out  = kbc_mindset_irq_out
};

/* Run the firmware up to the current emulated time. Every mailbox access and
   the one-second tick call this, so the controller answers the moment CPU
   looks at it while the host only pays for the accesses that happen. */
static void
kbc_mindset_poll(kbc_mindset_t *dev)
{
    uint64_t slice = (uint64_t) (((uint128_t) TIMER_USEC * KBC_MINDSET_SLICE_US) >> 32);
    uint32_t cycles;
    uint64_t delta;
    uint64_t denom;
    uint128_t num;

    if (dev == NULL)
        return;

    if ((dev->hooks != NULL) && (dev->hooks->kbd_poll != NULL))
        dev->hooks->kbd_poll();

    delta = tsc - dev->tsc;
    if (delta > slice)
        delta = slice;

    dev->tsc += delta;

    denom = (uint64_t) KBC_MINDSET_US_PER_CYC * TIMER_USEC;
    num   = (uint128_t) delta * KBC_MINDSET_CYC_PER_US * ((uint128_t) 1 << 32);
    num   += dev->acc;
    cycles = (uint32_t) (num / denom);
    dev->acc = (uint64_t) (num % denom);

    if (cycles > 0) {
        /* The keyboard scanner shares this timeline: its transmit line
           is sampled by the controller on every instruction, so the scanner
           is advanced by the same span after each step instead of running the
           controller in one batch and freezing the wire for the whole gap. */
        while (cycles > 0) {
            int cost = upi42_step(dev->mcu);

            if (cost <= 0)
                break;

            if ((dev->hooks != NULL) && (dev->hooks->kbd_advance != NULL))
                dev->hooks->kbd_advance((uint32_t) cost);

            if ((uint32_t) cost >= cycles)
                break;

            cycles -= (uint32_t) cost;
        }
    }
}

static void
kbc_mindset_tick(void *priv)
{
    kbc_mindset_t *dev = priv;

    if (dev == NULL)
        return;

    kbc_mindset_poll(dev);
    timer_advance_u64(&dev->timer, KBC_MINDSET_SLICE_US * TIMER_USEC);
}

/* The clock lives in the controller's register file as plain binary:
   82h/83h/84h are the seconds, minutes and hours and 86h/87h/88h the day,
   month and year counted from 1900, so the BIOS's own 1980-01-01 00:00:00
   default is 01h, 01h, 50h. The BIOS reads the first three at F800:1481 and
   the CLOCK$ driver passes them straight to MS-DOS, which prints what the
   bytes hold; its set path write the date back the same way. The firmware
   counts the same fields at internal RAM 03h/04h/05h.

   The controller is what switches the system's power, on the keyboard's
   power key or on its own alarm, so it runs from the standby supply and
   keeps the clock and the stored configuration while the system is off.
   Here that goes through the machine's NVR file. A soft reset leaves the
   controller running. */
static void
mind_rtc_tick(void *priv)
{
    kbc_mindset_t *dev = priv;

    if (dev == NULL)
        return;

    /* The firmware runs its own clock chain from its timer interrupts, so it
       has to be run even while nothing touches the mailbox. */
    kbc_mindset_poll(dev);

    timer_set_delay_u64(&dev->rtc_timer, (uint64_t) TIMER_USEC * 1000000u);
}

/* The controller answers at once; holding the busy bits up makes the BIOS's
   timed waits fall through to their failure path and retry. The status byte
   is what the firmware publishes through MOV STS,A. */
static uint8_t
mind_sys_status_read(UNUSED(uint16_t port), void *priv)
{
    kbc_mindset_t *dev = priv;

    kbc_mindset_poll(dev);
    return upi42_master_read_status(dev->mcu);
}

static void
mind_sys_index_write(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    kbc_mindset_t *dev = priv;

    /* The firmware latches every byte the host posts, one at a time. Keep
       the index too: the data read below needs to know which register the
       BIOS is asking for. */
    kbc_mindset_poll(dev);
    upi42_master_write_cmd(dev->mcu, val);
    dev->idx = val;
}

static uint8_t
mind_sys_data_read(UNUSED(uint16_t port), void *priv)
{
    kbc_mindset_t *dev = priv;
    uint8_t ret;

    kbc_mindset_poll(dev);
    ret = upi42_master_read_data(dev->mcu);

    /* Register 2 is the completion bit the firmware reports on T1, so the
       read is also the acknowledgement that ends the floppy operation: it
       clears the controller's own latch once answered, and the MCU's ack
       takes the board's latch down with it. */
    if ((dev->idx & 0x7f) == 0x02) {
        if ((dev->hooks != NULL) && (dev->hooks->fdc_ack != NULL))
            dev->hooks->fdc_ack();
    }

    return ret;
}

static void
mind_sys_data_write(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    kbc_mindset_t *dev = priv;

    kbc_mindset_poll(dev);
    upi42_master_write_data(dev->mcu, val);

    if (dev->idx & 0x80) {
        dev->nvr.regs[dev->idx & (KBC_MINDSET_REGS - 1)] = val;
        nvr_dosave = 1;
    }

    /* Register 9Dh is the stored configuration; bit 4 names the display
       device the BIOS is working for (1 = television, 0 = RGB monitor).
       The BIOS saves the byte and reloads the palette in that device's
       format whenever the configuration changes it, so the display
       processor has to decode the palette the same way. This is only an
       encoding choice, not an output switch: the board drives the TV/RF,
       composite and RGB connectors at once, and the supervisor processor
       has no hand in the video path at all. */
    if ((dev->idx == 0x9d) && (dev->hooks != NULL) &&
        (dev->hooks->display_device != NULL))
        dev->hooks->display_device((val & KBC_MINDSET_CONFIG_TV) != 0);
}

static uint16_t
mind_sys_status_readw(uint16_t port, void *priv)
{
    return (uint16_t) (mind_sys_status_read(port, priv) |
                       (mind_sys_data_read(port + 1, priv) << 8));
}

static void
mind_sys_index_writew(uint16_t port, uint16_t val, void *priv)
{
    mind_sys_index_write(port, (uint8_t) (val & 0xff), priv);
    mind_sys_data_write(port + 1, (uint8_t) (val >> 8), priv);
}

/* Follow the firmware's clock, and whatever else it changed by itself. */
static void
kbc_mindset_nvr_store(nvr_t *nvr)
{
    kbc_mindset_t *dev = (kbc_mindset_t *) nvr->data;

    for (uint8_t i = 0; i < KBC_MINDSET_REGS; i++)
        nvr->regs[i] = upi42_get_ram(dev->mcu, KBC_MINDSET_RAM_OFF + i);
}

/* Set the clock registers from the host's clock. */
static void
kbc_mindset_sync_clock(uint8_t *regs)
{
    static const int8_t offset[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    struct tm           tm = { 0 };
    int                 year;

    /* Keep the controller's own date if asked to. */
    if (time_keep_date) {
        tm.tm_mday = regs[KBC_MINDSET_REG_DAY];
        tm.tm_mon  = regs[KBC_MINDSET_REG_MONTH] - 1;
        tm.tm_year = regs[KBC_MINDSET_REG_YEAR];
        nvr_time_set_date(&tm);
    }
    nvr_time_get(&tm);

    /* The internal clock's weekday is only an approximation. */
    year       = tm.tm_year + 1900 - (tm.tm_mon < 2);
    tm.tm_wday = (year + (year / 4) - (year / 100) + (year / 400) + offset[tm.tm_mon] + tm.tm_mday) % 7;

    regs[KBC_MINDSET_REG_SEC]   = tm.tm_sec;
    regs[KBC_MINDSET_REG_MIN]   = tm.tm_min;
    regs[KBC_MINDSET_REG_HOUR]  = tm.tm_hour;
    regs[KBC_MINDSET_REG_WDAY]  = tm.tm_wday + 1;
    regs[KBC_MINDSET_REG_DAY]   = tm.tm_mday;
    regs[KBC_MINDSET_REG_MONTH] = tm.tm_mon + 1;
    regs[KBC_MINDSET_REG_YEAR]  = tm.tm_year;
}

/* Bring the controller to where it stood when the emulator was closed: let the
   firmware through its start-up, then give it its registers back. */
static void
kbc_mindset_restore(kbc_mindset_t *dev)
{
    uint8_t regs[KBC_MINDSET_REGS];

    for (int i = 0; (i < 1000) && (upi42_get_pc(dev->mcu) != KBC_MINDSET_MAIN_LOOP); i++)
        upi42_step(dev->mcu);

    for (uint8_t i = 0; i < KBC_MINDSET_REGS; i++)
        regs[i] = upi42_get_ram(dev->mcu, KBC_MINDSET_RAM_OFF + i);

    dev->nvr.size = KBC_MINDSET_REGS;
    dev->nvr.irq  = -1;
    dev->nvr.data = dev;
    dev->nvr.tick = kbc_mindset_nvr_store;
    nvr_init(&dev->nvr);

    if (!dev->nvr.is_new) {
        memcpy(regs, dev->nvr.regs, sizeof(regs));
        regs[KBC_MINDSET_REG_STATUS] &= ~KBC_MINDSET_STATUS_OFF;
        regs[KBC_MINDSET_REG_KEY] = 0x00;
    }
    if (time_sync & TIME_SYNC_ENABLED)
        kbc_mindset_sync_clock(regs);

    for (uint8_t i = 0; i < KBC_MINDSET_REGS; i++)
        upi42_set_ram(dev->mcu, KBC_MINDSET_RAM_OFF + i, regs[i]);
    memcpy(dev->nvr.regs, regs, sizeof(regs));
}

void
kbc_mindset_sys_set_hooks(kbc_mindset_t *dev, const kbc_mindset_hooks_t *hooks)
{
    if (dev == NULL)
        return;

    dev->hooks = hooks;
    kbc_mindset_restore(dev);

    /* Without a stored configuration the BIOS's own defaults name the
       television, so the palette arrives in the TV format until the BIOS saves
       one and reloads the palette. */
    if ((hooks != NULL) && (hooks->display_device != NULL)) {
        const uint8_t config = dev->nvr.regs[KBC_MINDSET_REG_CONFIG];

        hooks->display_device(!(config & KBC_MINDSET_CONFIG_SET) || (config & KBC_MINDSET_CONFIG_TV));
    }
}

static void *
kbc_mindset_init(UNUSED(const device_t *device))
{
    kbc_mindset_t *dev = (kbc_mindset_t *) calloc(1, sizeof(kbc_mindset_t));

    if (dev == NULL)
        return NULL;

    if (!mind_sysmcu_load(dev)) {
        free(dev);
        return NULL;
    }

    dev->mcu = upi42_create(UPI42_8049, dev->rom);
    if (dev->mcu == NULL) {
        free(dev);
        return NULL;
    }

    upi42_attach(dev->mcu, &kbc_mindset_upi42_hooks, dev);
    upi42_reset(dev->mcu);

    dev->tsc = tsc;
    dev->acc = 0;

    io_sethandler(0x8280, 0x0001,
                  mind_sys_data_read, NULL, NULL,
                  mind_sys_data_write, NULL, NULL, dev);
    io_sethandler(0x8282, 0x0001,
                  mind_sys_status_read, mind_sys_status_readw, NULL,
                  mind_sys_index_write, mind_sys_index_writew, NULL, dev);

    timer_add(&dev->timer, kbc_mindset_tick, dev, 0);
    timer_set_delay_u64(&dev->timer, KBC_MINDSET_SLICE_US * TIMER_USEC);

    timer_add(&dev->rtc_timer, mind_rtc_tick, dev, 0);
    timer_set_delay_u64(&dev->rtc_timer, (uint64_t) TIMER_USEC * 1000000u);

    return dev;
}

static void
kbc_mindset_close(void *priv)
{
    kbc_mindset_t *dev = priv;

    if (dev == NULL)
        return;

    timer_disable(&dev->timer);
    timer_disable(&dev->rtc_timer);
    timer_disable(&dev->nvr.onesec_time);
    nvr_close();
    free(dev->nvr.fn);

    io_removehandler(0x8280, 0x0001,
                     mind_sys_data_read, NULL, NULL,
                     mind_sys_data_write, NULL, NULL, dev);
    io_removehandler(0x8282, 0x0001,
                     mind_sys_status_read, mind_sys_status_readw, NULL,
                     mind_sys_index_write, mind_sys_index_writew, NULL, dev);

    if (dev->mcu != NULL)
        upi42_close(dev->mcu);

    free(dev);
}

const device_t kbc_mindset_device = {
    .name          = "Mindset Keyboard Controller",
    .internal_name = "kbc_mindset",
    .flags         = 0,
    .local         = 0,
    .init          = kbc_mindset_init,
    .close         = kbc_mindset_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
