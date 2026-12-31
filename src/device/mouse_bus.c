/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of Bus Mouse devices.
 *
 *          These devices were made by both Microsoft and Logitech. At
 *          first, Microsoft used the same protocol as Logitech, but did
 *          switch to their new protocol for their InPort interface. So,
 *          although alike enough to be handled in the same driver, they
 *          are not the same.
 *
 * NOTES:   Ported from Bochs with extensive modifications per testing
 *          of the real hardware, testing of drivers, and the old code.
 *
 *          Logitech Bus Mouse verified with:
 *            Linux Slackware 3.0
 *            Logitech LMouse.com 3.12
 *            Logitech LMouse.com 3.30
 *            Logitech LMouse.com 3.41
 *            Logitech LMouse.com 3.42
 *            Logitech LMouse.com 4.00
 *            Logitech LMouse.com 5.00
 *            Logitech LMouse.com 6.00
 *            Logitech LMouse.com 6.02 Beta
 *            Logitech LMouse.com 6.02
 *            Logitech LMouse.com 6.12
 *            Logitech LMouse.com 6.20
 *            Logitech LMouse.com 6.23
 *            Logitech LMouse.com 6.30
 *            Logitech LMouse.com 6.31E
 *            Logitech LMouse.com 6.34
 *            Logitech Mouse.exe 6.40
 *            Logitech Mouse.exe 6.41
 *            Logitech Mouse.exe 6.44
 *            Logitech Mouse.exe 6.46
 *            Logitech Mouse.exe 6.50
 *            Microsoft Mouse.com 2.00
 *            Microsoft Mouse.sys 3.00
 *            Microsoft Mouse.com 7.04
 *            Microsoft Mouse.com 8.21J
 *            Microsoft Windows 1.00 DR5
 *            Microsoft Windows 3.10.026
 *            Microsoft Windows 3.10.068 both MOUSE.DRV and LMOUSE.DRV
 *            Microsoft Windows NT 3.1
 *            Microsoft Windows 95
 *
 *          InPort verified with:
 *            Linux Slackware 3.0
 *            Logitech LMouse.com 6.12
 *            Logitech LMouse.com 6.41
 *            Microsoft Windows 3.10.068 both MOUSE.DRV and LMOUSE.DRV
 *            Microsoft Windows NT 3.1
 *            Microsoft Windows 98 SE
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 200?-2019 Bochs.
 *          Copyright 2017-2019 Miran Grca.
 *          Copyright 1989-2019 Fred N. van Kempen.
 */
#include <inttypes.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/io.h>
#include <86box/pic.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/mouse.h>
#include <86box/plat.h>
#include <86box/plat_unused.h>
#include <86box/random.h>
#include <86box/ppi.h>
#include <86box/mouse_logibus.h>

/* MS Inport Bus Mouse Adapter */
#define INP_PORT_CONTROL      0x0000
#define INP_PORT_DATA         0x0001
#define INP_PORT_SIGNATURE    0x0002
#define INP_PORT_CONFIG       0x0003

#define INP_CTRL_READ_BUTTONS 0x00
#define INP_CTRL_READ_X       0x01
#define INP_CTRL_READ_Y       0x02
#define INP_CTRL_COMMAND      0x07
#define INP_CTRL_RAISE_IRQ    0x16
#define INP_CTRL_RESET        0x80

#define INP_HOLD_COUNTER      (1 << 5)
#define INP_ENABLE_TIMER_IRQ  (1 << 4)
#define INP_ENABLE_DATA_IRQ   (1 << 3)
#define INP_PERIOD_MASK       0x07

/* MS/Logictech Standard Bus Mouse Adapter */
#define BUSM_PORT_DATA      0x0000
#define BUSM_PORT_SIGNATURE 0x0001
#define BUSM_PORT_CONTROL   0x0002
#define BUSM_PORT_CONFIG    0x0003

/* Port C bits are LOGIBUS_* in mouse_logibus.h. */
#define DEVICE_ACTIVE       (1 << 7) /* 8255 mode-set flag in the control word */

#define FLAG_INPORT         (1 << 0)
#define FLAG_ENABLED        (1 << 1)
#define FLAG_HOLD           (1 << 2)
#define FLAG_TIMER_INT      (1 << 3)
#define FLAG_DATA_INT       (1 << 4)

static const uint8_t periods[4] = { 30, 50, 100, 200 };

/* Our mouse device. */
typedef struct mouse {
    uint8_t current_b;
    uint8_t control_val;
    uint8_t command_val;
    uint8_t pad;

    int8_t current_x;
    int8_t current_y;

    int base;
    int irq;
    int bn;
    int flags;
    int mouse_buttons;
    int mouse_buttons_last;
    int toggle_counter;
    int timer_enabled;

    double     period;
    pc_timer_t timer; /* mouse event timer */

    /* MS/Logitech standard bus mouse only. */
    i8255_t           ppi;
    logibus_counter_t ctr;
    uint8_t           irq_lines; /* port C low nibble as the guest reads it next */
    uint8_t           sig_latch; /* last byte written to port B */
    uint8_t           bsr_lower; /* ignore port C output callbacks for BSR on PC3..0 */
} mouse_t;

#ifdef ENABLE_MOUSE_BUS_LOG
int bm_do_log = ENABLE_MOUSE_BUS_LOG;

static void
bm_log(const char *fmt, ...)
{
    va_list ap;

    if (bm_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define bm_log(fmt, ...)
#endif

/*
 * MS/Logitech standard bus mouse.
 *
 * The board is an 8255 (src/ppi.c) set to 91h by the drivers: port A reads
 * the counters and buttons (mouse_logibus.c), port B is a scratch latch the
 * drivers use as a signature, the upper half of port C drives the counter
 * glue and the lower half reads back interrupt lines IRQ5 (bit 0) to IRQ2
 * (bit 3). At power-up the 8255 is in its 9Bh all-input state.
 */
static uint8_t
lt_irq_mask(const mouse_t *dev)
{
    if ((dev->irq < 2) || (dev->irq > 5))
        return 0x00;

    return (uint8_t) ((1 << 5) >> dev->irq);
}

/* Bring host motion into the counters, stopping short of their eight-bit
   limits instead of wrapping. */
static void
lt_pull_motion(mouse_t *dev)
{
    int delta_x;
    int delta_y;
    int min_x;
    int max_x;
    int min_y;
    int max_y;

    if (!mouse_capture && !mouse_automation && !(video_fullscreen && !fullscreen_ui_visible))
        return;

    logibus_counter_room(&dev->ctr, &min_x, &max_x, &min_y, &max_y);
    mouse_subtract_x(&delta_x, NULL, min_x, max_x, 0);
    mouse_subtract_y(&delta_y, NULL, min_y, max_y, 0, 0);
    logibus_counter_motion(&dev->ctr, delta_x, delta_y);
}

static uint8_t
lt_ppi_in_a(void *priv)
{
    const mouse_t *dev = (mouse_t *) priv;

    return logibus_counter_data(&dev->ctr);
}

/* Drivers check the board with a signature written to port B; the board
   answers with it even before the 8255 has been configured. */
static uint8_t
lt_ppi_in_b(void *priv)
{
    const mouse_t *dev = (mouse_t *) priv;

    return dev->sig_latch;
}

/* Each read restores the interrupt lines high. While the timer interrupt is
   enabled the board's own line toggles, which drivers watch to find its IRQ. */
static uint8_t
lt_ppi_in_c(void *priv)
{
    mouse_t      *dev  = (mouse_t *) priv;
    const uint8_t mask = lt_irq_mask(dev);
    const uint8_t ret  = (dev->ppi.output[I8255_PORT_C] & 0xf0) | dev->irq_lines;

    dev->irq_lines = 0x0f;
    if (dev->flags & FLAG_TIMER_INT)
        dev->irq_lines = (dev->irq_lines & ~mask) | (random_generate() & mask);

    return ret;
}

static void
lt_ppi_out_c(uint8_t val, void *priv)
{
    mouse_t *dev = (mouse_t *) priv;

    if (dev->bsr_lower)
        return;

    /* Account for host motion up to the latching edge. */
    if ((val & LOGIBUS_HOLD) && !(dev->ctr.control & LOGIBUS_HOLD))
        lt_pull_motion(dev);
    (void) logibus_counter_control(&dev->ctr, val);

    if (dev->timer_enabled && !(val & LOGIBUS_IRQ_OFF))
        dev->flags |= FLAG_TIMER_INT;
    else
        dev->flags &= ~FLAG_TIMER_INT;

    dev->irq_lines = 0x0f;
    if (dev->irq != -1)
        picintc(1 << dev->irq);
}

static uint8_t
lt_read(uint16_t port, void *priv)
{
    mouse_t *dev = (mouse_t *) priv;
    uint8_t  value;

    if ((port & 0x03) == BUSM_PORT_CONFIG) {
        /* The 8255 control word cannot be read back. The board answers with
           the upper half of port C and its interrupt line low once it has
           been configured, 0xff at power-up. */
        if (dev->flags & FLAG_ENABLED)
            value = ((dev->ppi.output[I8255_PORT_C] & 0xf0) | 0x0f) & ~lt_irq_mask(dev);
        else
            value = 0xff;
    } else
        value = i8255_read(&dev->ppi, port & 0x03);

    bm_log("DEBUG: read from address 0x%04x, value = 0x%02x\n", port, value);

    return value;
}

static uint8_t
ms_read(uint16_t port, void *priv)
{
    mouse_t *dev   = (mouse_t *) priv;
    uint8_t  value = 0xff;

    switch (port & 0x03) {
        case INP_PORT_CONTROL:
            value = dev->control_val;
            break;
        case INP_PORT_DATA:
            switch (dev->command_val) {
                case INP_CTRL_READ_BUTTONS:
                    value = dev->current_b;
                    break;
                case INP_CTRL_READ_X:
                    value          = dev->current_x;
                    dev->current_x = 0;
                    break;
                case INP_CTRL_READ_Y:
                    value          = dev->current_y;
                    dev->current_y = 0;
                    break;
                case INP_CTRL_COMMAND:
                    value = dev->control_val;
                    break;

                default:
                    bm_log("ERROR: Reading data port in unsupported mode 0x%02x\n", dev->control_val);
            }
            break;
        case INP_PORT_SIGNATURE:
            if (dev->toggle_counter)
                value = 0x12;
            else
                value = 0xDE;
            dev->toggle_counter ^= 1;
            break;
        case INP_PORT_CONFIG:
            bm_log("ERROR: Unsupported read from port 0x%04x\n", port);
            break;

        default:
            break;
    }

    bm_log("DEBUG: read from address 0x%04x, value = 0x%02x\n", port, value);

    return value;
}

static void
lt_write(uint16_t port, uint8_t val, void *priv)
{
    mouse_t      *dev = (mouse_t *) priv;
    const uint8_t reg = port & 0x03;

    bm_log("DEBUG: write  to address 0x%04x, value = 0x%02x\n", port, val);

    if (reg == BUSM_PORT_SIGNATURE)
        dev->sig_latch = val;

    if ((reg == BUSM_PORT_CONFIG) && !(val & DEVICE_ACTIVE)) {
        /* Bit set/reset: lower port C bits are IRQ inputs in mode 91h,
           and BSR writes do not reset the IRQ readout latch. */
        const uint8_t bit       = (val >> 1) & 0x07;
        const uint8_t irq_lines = dev->irq_lines;

        if (bit < 4) {
            dev->bsr_lower = 1;
            i8255_write(&dev->ppi, reg, val);
            dev->bsr_lower = 0;
        } else {
            i8255_write(&dev->ppi, reg, val);
            dev->irq_lines = irq_lines;
        }
        return;
    }

    i8255_write(&dev->ppi, reg, val);

    /* Drivers set 91h: port A in, port B out, port C upper out, lower in. */
    if ((reg == BUSM_PORT_CONFIG) && (val & DEVICE_ACTIVE)) {
        dev->flags |= FLAG_ENABLED;
        dev->irq_lines = 0x0f & ~lt_irq_mask(dev);
    }
}

/* Handle a WRITE operation to one of our registers. */
static void
ms_write(uint16_t port, uint8_t val, void *priv)
{
    mouse_t *dev = (mouse_t *) priv;

    bm_log("DEBUG: write  to address 0x%04x, value = 0x%02x\n", port, val);

    switch (port & 0x03) {
        case INP_PORT_CONTROL:
            /* Bit 7 is reset. */
            if (val & INP_CTRL_RESET)
                dev->control_val = 0;

            /* Bits 0-2 are the internal register index. */
            switch (val & 0x07) {
                case INP_CTRL_COMMAND:
                case INP_CTRL_READ_BUTTONS:
                case INP_CTRL_READ_X:
                case INP_CTRL_READ_Y:
                    dev->command_val = val & 0x07;
                    break;

                default:
                    bm_log("ERROR: Unsupported command written to port 0x%04x (value = 0x%02x)\n", port, val);
            }
            break;
        case INP_PORT_DATA:
            if (dev->irq != -1)
                picintc(1 << dev->irq);
            switch (dev->command_val) {
                case INP_CTRL_COMMAND:
                    if (val & INP_HOLD_COUNTER)
                        dev->flags |= FLAG_HOLD;
                    else
                        dev->flags &= ~FLAG_HOLD;

                    if (val & INP_ENABLE_TIMER_IRQ)
                        dev->flags |= FLAG_TIMER_INT;
                    else
                        dev->flags &= ~FLAG_TIMER_INT;

                    if (val & INP_ENABLE_DATA_IRQ)
                        dev->flags |= FLAG_DATA_INT;
                    else
                        dev->flags &= ~FLAG_DATA_INT;

                    switch (val & INP_PERIOD_MASK) {
                        case 0:
                            dev->period = 0.0;
                            timer_disable(&dev->timer);
                            dev->timer_enabled = 0;
                            break;

                        case 1:
                        case 2:
                        case 3:
                        case 4:
                            dev->period        = (1000000.0 / (double) periods[(val & INP_PERIOD_MASK) - 1]);
                            dev->timer_enabled = (val & INP_ENABLE_TIMER_IRQ) ? 1 : 0;
                            timer_disable(&dev->timer);
                            if (dev->timer_enabled)
                                timer_set_delay_u64(&dev->timer, (uint64_t) (dev->period * (double) TIMER_USEC));
                            bm_log("DEBUG: Timer is now %sabled at period %i\n", (val & INP_ENABLE_TIMER_IRQ) ? "en" : "dis", (int32_t) dev->period);
                            break;

                        case 6:
                            if ((val & INP_ENABLE_TIMER_IRQ) && (dev->irq != -1))
                                picint(1 << dev->irq);
                            dev->control_val &= INP_PERIOD_MASK;
                            dev->control_val |= (val & ~INP_PERIOD_MASK);
                            return;

                        default:
                            bm_log("ERROR: Unsupported period written to port 0x%04x (value = 0x%02x)\n", port, val);
                    }

                    dev->control_val = val;

                    break;

                default:
                    bm_log("ERROR: Unsupported write to port 0x%04x (value = 0x%02x)\n", port, val);
            }
            break;
        case INP_PORT_SIGNATURE:
        case INP_PORT_CONFIG:
            bm_log("ERROR: Unsupported write to port 0x%04x (value = 0x%02x)\n", port, val);
            break;

        default:
            break;
    }
}

/* The emulator calls us with an update on the host mouse device. */
static int
bm_poll(void *priv)
{
    mouse_t *dev = (mouse_t *) priv;
    int delta_x;
    int delta_y;
    int xor;
    int b = mouse_get_buttons_ex();

    if (!mouse_capture && !mouse_automation && !(video_fullscreen && !fullscreen_ui_visible))
        return 1;

    if (!(dev->flags & FLAG_ENABLED))
        return 1; /* Mouse is disabled, do nothing. */

    if (!mouse_state_changed()) {
        dev->mouse_buttons_last = 0x00;
        return 1; /* State has not changed, do nothing. */
    }

    if (!(dev->flags & FLAG_INPORT)) {
        /* The buttons are wired straight to port A; the counters take the
           motion when the guest latches them. */
        logibus_counter_set_buttons(&dev->ctr, (dev->bn == 3) ? b : (b & 3));
        dev->mouse_buttons_last = b;

        if (!dev->timer_enabled && (dev->flags & FLAG_DATA_INT) && (dev->irq != -1)) {
            picint(1 << dev->irq);
            bm_log("DEBUG: Data Interrupt Fired...\n");
        }

        return 0;
    }

    /* Converts button states from MRL to LMR. */
    dev->mouse_buttons = (uint8_t) (((b & 1) << 2) | ((b & 2) >> 1));
    if (dev->bn == 3)
        dev->mouse_buttons |= ((b & 4) >> 1);

    if (!dev->timer_enabled) {
        /* This is an InPort mouse in data interrupt mode,
           so update bits 6-3 here. */

        /* If the mouse has moved, set bit 6. */
        if (mouse_moved())
            dev->mouse_buttons |= 0x40;

        /* Set bits 3-5 according to button state changes. */
        xor = ((dev->current_b ^ dev->mouse_buttons) & 0x07) << 3;
        dev->mouse_buttons |= xor;
    }

    dev->mouse_buttons_last = b;

    if (!dev->timer_enabled) {
        /* If the counters are not frozen, update them. */
        if (!(dev->flags & FLAG_HOLD)) {
            mouse_subtract_coords(&delta_x, &delta_y, NULL, NULL, -128, 127, 0, 0);

            dev->current_x = (int8_t) delta_x;
            dev->current_y = (int8_t) delta_y;

            dev->current_b = dev->mouse_buttons;
        }

        /* Send interrupt. */
        if ((dev->flags & FLAG_DATA_INT) && (dev->irq != -1)) {
            picint(1 << dev->irq);
            bm_log("DEBUG: Data Interrupt Fired...\n");
        }
    }

    return 0;
}

/* The timer calls us on every tick if an InPort mouse is in timer mode. */
static void
bm_update_data(mouse_t *dev)
{
    int delta_x;
    int delta_y;
    int xor;

    /* If the counters are not frozen, update them. */
    if ((mouse_capture || mouse_automation || (video_fullscreen && !fullscreen_ui_visible)) && !(dev->flags & FLAG_HOLD)) {
        /* Update the deltas and the delays. */
        mouse_subtract_coords(&delta_x, &delta_y, NULL, NULL, -128, 127, 0, 0);

        dev->current_x = (int8_t) delta_x;
        dev->current_y = (int8_t) delta_y;
    } else
        delta_x = delta_y = 0;

    /* Update current_b always, and update bits 6-3 (mouse moved and button
       state changed) here. */
    xor            = ((dev->current_b ^ dev->mouse_buttons) & 0x07) << 3;
    dev->current_b = (dev->mouse_buttons & 0x87) | xor;
    if (delta_x || delta_y)
        dev->current_b |= 0x40;
}

/* Called at the configured period (InPort mouse) or 45 times per second (MS/Logitech Bus mouse). */
static void
bm_timer(void *priv)
{
    mouse_t *dev = (mouse_t *) priv;

    bm_log("DEBUG: Timer Tick (flags=%08X)...\n", dev->flags);

    /* The period is configured either via emulator settings (for MS/Logitech Bus mouse)
       or via software (for InPort mouse). */
    timer_advance_u64(&dev->timer, (uint64_t) (dev->period * (double) TIMER_USEC));

    if ((dev->flags & FLAG_TIMER_INT) && (dev->irq != -1)) {
        picint(1 << dev->irq);
        bm_log("DEBUG: Timer Interrupt Fired...\n");
    }

    if (dev->flags & FLAG_INPORT)
        bm_update_data(dev);
}

/* Release all resources held by the device. */
static void
bm_close(void *priv)
{
    mouse_t *dev = (mouse_t *) priv;

    if (dev)
        free(dev);
}

/* Set the mouse's IRQ. */
void
mouse_bus_set_irq(void *priv, int irq)
{
    mouse_t *dev = (mouse_t *) priv;

    dev->irq = irq;
}

/* Initialize the device for use by the user. */
static void *
bm_init(const device_t *info)
{
    mouse_t *dev;
    int      hz;

    dev = (mouse_t *) calloc(1, sizeof(mouse_t));

    if ((info->local & ~MOUSE_TYPE_ONBOARD) == MOUSE_TYPE_INPORT)
        dev->flags = FLAG_INPORT;
    else
        dev->flags = 0;

    if (info->local & MOUSE_TYPE_ONBOARD) {
        dev->base = 0x023c;
        dev->irq  = -1;
        dev->bn   = 2;
    } else {
        dev->base = device_get_config_hex16("base");
        dev->irq  = device_get_config_int("irq");
        dev->bn   = device_get_config_int("buttons");
    }
    mouse_set_buttons(dev->bn);

    dev->mouse_buttons      = 0;
    dev->mouse_buttons_last = 0;
    dev->current_x = dev->current_y = 0;
    dev->current_b                  = 0;
    dev->command_val                = 0; /* command byte */
    dev->toggle_counter             = 0; /* signature byte / IRQ bit toggle */
    dev->period                     = 0.0;

    timer_add(&dev->timer, bm_timer, dev, 0);

    if (dev->flags & FLAG_INPORT) {
        dev->control_val = 0; /* the control port value */
        dev->flags |= FLAG_ENABLED;

        io_sethandler(dev->base, 4,
                      ms_read, NULL, NULL, ms_write, NULL, NULL, dev);

        dev->timer_enabled = 0;
    } else {
        hz = device_get_config_int("hz");
        if (hz > 0) {
            dev->period        = (1000000.0 / (double) hz);
            dev->timer_enabled = 1;
        } else {
            dev->flags |= FLAG_DATA_INT;
            dev->timer_enabled = 0;
        }

        logibus_counter_reset(&dev->ctr, 0x00);
        dev->irq_lines = 0x0f;
        i8255_set_priv(&dev->ppi, dev);
        i8255_set_in(&dev->ppi, I8255_PORT_A, lt_ppi_in_a);
        i8255_set_in(&dev->ppi, I8255_PORT_B, lt_ppi_in_b);
        i8255_set_in(&dev->ppi, I8255_PORT_C, lt_ppi_in_c);
        i8255_set_out(&dev->ppi, I8255_PORT_C, lt_ppi_out_c);
        i8255_reset(&dev->ppi); /* 9Bh: every port an input */
        dev->irq_lines = 0x0f;

        io_sethandler(dev->base, 4,
                      lt_read, NULL, NULL, lt_write, NULL, NULL, dev);

        if (dev->timer_enabled)
            timer_set_delay_u64(&dev->timer, (uint64_t) (dev->period * (double) TIMER_USEC));
    }

    if (dev->flags & FLAG_INPORT)
        bm_log("MS Inport BusMouse initialized\n");
    else
        bm_log("Standard MS/Logitech BusMouse initialized\n");

    mouse_set_sample_rate(0.0);

    mouse_set_poll(bm_poll, dev);

    return dev;
}

static const device_config_t lt_config[] = {
  // clang-format off
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x23c,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "0x230", .value = 0x230 },
            { .description = "0x234", .value = 0x234 },
            { .description = "0x238", .value = 0x238 },
            { .description = "0x23C", .value = 0x23c },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "irq",
        .description    = "IRQ",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 5,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "IRQ 2", .value = 2 },
            { .description = "IRQ 3", .value = 3 },
            { .description = "IRQ 4", .value = 4 },
            { .description = "IRQ 5", .value = 5 },
            { .description = ""                  }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "hz",
        .description    = "Hz",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 45,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Non-timed (original)",       .value =  0 },
            { .description = "30 Hz (JMP2 = 1)",           .value = 30 },
            { .description = "45 Hz (JMP2 not populated)", .value = 45 },
            { .description = "60 Hz (JMP2 = 2)",           .value = 60 },
            { .description = ""                                        }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "buttons",
        .description    = "Buttons",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Two",   .value = 2 },
            { .description = "Three", .value = 3 },
            { .description = ""                  }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

static const device_config_t ms_config[] = {
  // clang-format off
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x23c,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "0x230", .value = 0x230 },
            { .description = "0x234", .value = 0x234 },
            { .description = "0x238", .value = 0x238 },
            { .description = "0x23C", .value = 0x23c },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "irq",
        .description    = "IRQ",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 5,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "IRQ 2", .value = 2 },
            { .description = "IRQ 3", .value = 3 },
            { .description = "IRQ 4", .value = 4 },
            { .description = "IRQ 5", .value = 5 },
            { .description = ""                  }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "buttons",
        .description    = "Buttons",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Two",   .value = 2 },
            { .description = "Three", .value = 3 },
            { .description = ""                  }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

const device_t mouse_logibus_device = {
    .name          = "Logitech/Microsoft Bus Mouse",
    .internal_name = "logibus",
    .flags         = DEVICE_ISA | DEVICE_SIDECAR,
    .local         = MOUSE_TYPE_LOGIBUS,
    .init          = bm_init,
    .close         = bm_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = lt_config
};

const device_t mouse_logibus_onboard_device = {
    .name          = "Logitech Bus Mouse (On-Board)",
    .internal_name = "logibus_onboard",
    .flags         = DEVICE_ISA,
    .local         = MOUSE_TYPE_LOGIBUS | MOUSE_TYPE_ONBOARD,
    .init          = bm_init,
    .close         = bm_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t mouse_msinport_device = {
    .name          = "Microsoft Bus Mouse (InPort)",
    .internal_name = "msbus",
    .flags         = DEVICE_ISA | DEVICE_SIDECAR,
    .local         = MOUSE_TYPE_INPORT,
    .init          = bm_init,
    .close         = bm_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = ms_config
};
