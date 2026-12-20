/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the NEC PC-9861K RS-232C expansion board.
 *
 *          The C-Bus board carries two more 8251A channels next to the
 *          built-in one (which is extension channel 1):
 *
 *            channel   signal  data  command/status   COM slot
 *            ch 2      0B0h    0B1h  0B3h             COM2
 *            ch 3      0B2h    0B9h  0BBh             COM3
 *
 *          The signal port reads the CI, CS and CD receivers in bits 7-5
 *          (active low, as on the built-in port's 33h) and the channel's
 *          interrupt jumper in bits 1-0; a write sets the interrupt enables
 *          (bit 2 TxRDY, bit 1 TxEMPTY, bit 0 RxRDY).  The bit rate is set
 *          by DIP switches on the board, so the 8251's TxC/RxC is a fixed
 *          16 x the selected rate.
 *
 *          The board is fitted while either COM slot is enabled in the
 *          Ports settings, and then both channels respond, as on the real
 *          board; whatever is attached to a channel's slot is its peer, and
 *          a disabled slot leaves the channel with nothing attached.
 *
 * Authors: Cacodemon345
 *
 *          Copyright 2026 Cacodemon345.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/pic.h>
#include <86box/char.h>
#include <86box/serial.h>
#include <86box/plat_unused.h>

#ifdef ENABLE_PC9861K_LOG
int pc9861k_do_log = ENABLE_PC9861K_LOG;

static void
pc9861k_log(const char *fmt, ...)
{
    va_list ap;

    if (pc9861k_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define pc9861k_log(fmt, ...)
#endif

#define PC9861K_SIG_CI 0x80u
#define PC9861K_SIG_CS 0x40u
#define PC9861K_SIG_CD 0x20u

/* Interrupt enables, written to the signal port. */
#define PC9861K_IE_RXRDY   0x01u
#define PC9861K_IE_TXEMPTY 0x02u
#define PC9861K_IE_TXRDY   0x04u

typedef struct pc9861k_ch_t {
    void    *usart;   /* 8251, a device_t instance of the shared core */
    int      irq;     /* PC-98 IRQ number */
    uint8_t  jumper;  /* interrupt jumper position, read back in bits 1-0 */
    uint8_t  ie;      /* interrupt enables */
    uint8_t  pending; /* interrupt line state */
    uint16_t sig_port;
    uint16_t data_port;
    uint16_t ctl_port;
} pc9861k_ch_t;

typedef struct pc9861k_t {
    pc9861k_ch_t ch[2];
} pc9861k_t;

/* The channel 3 INT4 jumper uses whichever of INT41 (IRQ 10) and INT42
   (IRQ 11) the internal FDD leaves free. We currently route it to IRQ 10.
   NEC System Configuration Guide, section 2.2, PC-9861K ch 3, note 1.
   https://support.nec-lavie.jp/e-manual/m/ms/vp3/sc/v1/mst/rsy____1.pdf#page=10 */
static const int pc9861k_irqs[2][4] = {
    { 3, 5, 6, 9 },    /* ch 2: INT0, INT1, INT2, INT3 */
    { 3, 10, 12, 13 }  /* ch 3: INT0, INT4, INT5, INT6 */
};

static const uint16_t pc9861k_ports[2][3] = {
    { 0x00b0, 0x00b1, 0x00b3 },
    { 0x00b2, 0x00b9, 0x00bb }
};

static void
pc9861k_recalc_irq(pc9861k_ch_t *ch)
{
    uint8_t status  = i8251_get_status(ch->usart);
    uint8_t pending = ((ch->ie & PC9861K_IE_RXRDY) && (status & I8251_ST_RXRDY)) ||
                      ((ch->ie & PC9861K_IE_TXRDY) && (status & I8251_ST_TXRDY)) ||
                      ((ch->ie & PC9861K_IE_TXEMPTY) && (status & I8251_ST_TXEMPTY));

    if (pending)
        picint(1u << ch->irq);
    else if (ch->pending)
        picintc(1u << ch->irq);
    ch->pending = pending;
}

static void
pc9861k_line(void *opaque, UNUSED(int level))
{
    pc9861k_recalc_irq((pc9861k_ch_t *) opaque);
}

static uint8_t
pc9861k_signal_read(pc9861k_ch_t *ch)
{
    uint32_t lines = i8251_get_modem_status(ch->usart);
    uint8_t  ret   = PC9861K_SIG_CI | PC9861K_SIG_CS | PC9861K_SIG_CD;

    if (lines & CHAR_COM_RI)
        ret &= ~PC9861K_SIG_CI;
    if (lines & CHAR_COM_CTS)
        ret &= ~PC9861K_SIG_CS;
    if (lines & CHAR_COM_DCD)
        ret &= ~PC9861K_SIG_CD;

    return ret | (ch->jumper & 3u);
}

static pc9861k_ch_t *
pc9861k_find(pc9861k_t *dev, uint16_t port, int *reg)
{
    for (int i = 0; i < 2; i++) {
        pc9861k_ch_t *ch = &dev->ch[i];

        if (ch->usart == NULL)
            continue;
        if (port == ch->sig_port)
            *reg = 0;
        else if (port == ch->data_port)
            *reg = 1;
        else if (port == ch->ctl_port)
            *reg = 2;
        else
            continue;
        return ch;
    }

    return NULL;
}

static uint8_t
pc9861k_in(uint16_t port, void *priv)
{
    int           reg = 0;
    pc9861k_ch_t *ch  = pc9861k_find((pc9861k_t *) priv, port, &reg);
    uint8_t       ret = 0xff;

    if (ch != NULL) {
        if (reg == 0)
            ret = pc9861k_signal_read(ch);
        else {
            ret = i8251_read_ctl(ch->usart, reg == 2);
            /* Reading the data register clears RxRDY. */
            pc9861k_recalc_irq(ch);
        }
    }

    return ret;
}

static void
pc9861k_out(uint16_t port, uint8_t val, void *priv)
{
    int           reg = 0;
    pc9861k_ch_t *ch  = pc9861k_find((pc9861k_t *) priv, port, &reg);

    if (ch == NULL)
        return;

    if (reg == 0) {
        ch->ie = val & (PC9861K_IE_RXRDY | PC9861K_IE_TXEMPTY | PC9861K_IE_TXRDY);
        pc9861k_log("PC-9861K: %04X interrupt enables %02X\n", port, ch->ie);
    } else
        i8251_write_ctl(ch->usart, reg == 2, val);

    pc9861k_recalc_irq(ch);
}

static void
pc9861k_reset(void *priv)
{
    pc9861k_t *dev = (pc9861k_t *) priv;

    for (int i = 0; i < 2; i++) {
        pc9861k_ch_t *ch = &dev->ch[i];

        if (ch->usart == NULL)
            continue;
        ch->ie = 0;
        pc9861k_recalc_irq(ch);
    }
}

static void *
pc9861k_init(UNUSED(const device_t *info))
{
    static const char *const irq_names[2]  = { "ch2_irq", "ch3_irq" };
    static const char *const baud_names[2] = { "ch2_baud", "ch3_baud" };
    pc9861k_t *dev = (pc9861k_t *) calloc(1, sizeof(pc9861k_t));

    for (int i = 0; i < 2; i++) {
        pc9861k_ch_t *ch   = &dev->ch[i];
        const int     com  = 1 + i; /* COM2 / COM3 */
        uint32_t      baud = (uint32_t) device_get_config_int(baud_names[i]);

        ch->jumper    = (uint8_t) device_get_config_int(irq_names[i]);
        ch->irq       = pc9861k_irqs[i][ch->jumper];
        ch->sig_port  = pc9861k_ports[i][0];
        ch->data_port = pc9861k_ports[i][1];
        ch->ctl_port  = pc9861k_ports[i][2];

        ch->usart = device_add_params(&i8251_device, (void *) (uintptr_t) com);
        i8251_set_status_callbacks(ch->usart, ch, pc9861k_line, pc9861k_line, pc9861k_line);
        i8251_set_clock(ch->usart, (double) baud * 16.0);

        io_sethandler(ch->sig_port, 1, pc9861k_in, NULL, NULL, pc9861k_out, NULL, NULL, dev);
        io_sethandler(ch->data_port, 1, pc9861k_in, NULL, NULL, pc9861k_out, NULL, NULL, dev);
        io_sethandler(ch->ctl_port, 1, pc9861k_in, NULL, NULL, pc9861k_out, NULL, NULL, dev);

        pc9861k_log("PC-9861K: ch %i on COM%i, IRQ %i, %u bps\n", i + 2, com + 1, ch->irq, baud);
    }

    return dev;
}

static void
pc9861k_close(void *priv)
{
    pc9861k_t *dev = (pc9861k_t *) priv;

    for (int i = 0; i < 2; i++) {
        if (dev->ch[i].pending)
            picintc(1u << dev->ch[i].irq);
    }

    /* The 8251 instances are devices of their own and close themselves. */
    free(dev);
}

// clang-format off
static const device_config_t pc9861k_config[] = {
    {
        .name        = "ch2_irq",
        .description = "Channel 2 (COM2) interrupt",
        .type        = CONFIG_SELECTION,
        .default_int = 0,
        .selection   = {
            { .description = "INT0 (IRQ 3)", .value = 0 },
            { .description = "INT1 (IRQ 5)", .value = 1 },
            { .description = "INT2 (IRQ 6)", .value = 2 },
            { .description = "INT3 (IRQ 9)", .value = 3 },
            { .description = ""                         }
        }
    },
    {
        .name        = "ch3_irq",
        .description = "Channel 3 (COM3) interrupt",
        .type        = CONFIG_SELECTION,
        .default_int = 2,
        .selection   = {
            { .description = "INT0 (IRQ 3)",  .value = 0 },
            { .description = "INT4",          .value = 1 },
            { .description = "INT5 (IRQ 12)", .value = 2 },
            { .description = "INT6 (IRQ 13)", .value = 3 },
            { .description = ""                          }
        }
    },
    {
        .name        = "ch2_baud",
        .description = "Channel 2 (COM2) bit rate (bps)",
        .type        = CONFIG_SELECTION,
        .default_int = 9600,
        .selection   = {
            { .description = "75",   .value = 75    },
            { .description = "150",  .value = 150   },
            { .description = "300",  .value = 300   },
            { .description = "600",  .value = 600   },
            { .description = "1200", .value = 1200  },
            { .description = "2400", .value = 2400  },
            { .description = "4800", .value = 4800  },
            { .description = "9600", .value = 9600  },
            { .description = "19200",.value = 19200 },
            { .description = "38400",.value = 38400 },
            { .description = ""                     }
        }
    },
    {
        .name        = "ch3_baud",
        .description = "Channel 3 (COM3) bit rate (bps)",
        .type        = CONFIG_SELECTION,
        .default_int = 9600,
        .selection   = {
            { .description = "75",   .value = 75    },
            { .description = "150",  .value = 150   },
            { .description = "300",  .value = 300   },
            { .description = "600",  .value = 600   },
            { .description = "1200", .value = 1200  },
            { .description = "2400", .value = 2400  },
            { .description = "4800", .value = 4800  },
            { .description = "9600", .value = 9600  },
            { .description = "19200",.value = 19200 },
            { .description = "38400",.value = 38400 },
            { .description = ""                     }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t pc9861k_device = {
    .name          = "NEC PC-9861K RS-232C Expansion Board",
    .internal_name = "pc9861k",
    .flags         = DEVICE_CBUS,
    .local         = 0,
    .init          = pc9861k_init,
    .close         = pc9861k_close,
    .reset         = pc9861k_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = pc9861k_config
};
