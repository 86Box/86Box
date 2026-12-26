/*
 * 86Box       A hypervisor and IBM PC system emulator.
 *
 *             The PC Card controller: a Vadem VG-469 (Intel 82365SL
 *             compatible) on ISA, two sockets.  The register set is
 *             pcic_exca.c's; this file adds what is Vadem's:
 *
 *   0x00  the revision: the Intel one (0x83, B step; 0x84 in C step mode)
 *         until the unique registers are unlocked, then the Vadem one
 *         (0x8D) once VADEMREV is set
 *   0x04  with Explicit Write Back (0x1E bit 2) the status change bits are
 *         cleared by writing 1 to them instead of by reading them
 *   0x16  the software card detect interrupt needs its enable in 0x05
 *   0x1E  global control (shared by the sockets)
 *   0x1F  card voltage sense
 *   0x2F  card voltage select: 3.3 V is off limits to the Vcc switch when
 *         it selects "reserved"
 *   0x38-0x3F, 0x78-0x7F
 *         the unique registers, locked after reset: the unlock is two
 *         consecutive writes of 0x0E and 0x37 to the index register
 *
 * It is the VG-469 of the Siemens Simatic OP47 (on the board, at 0x3E0) and
 * a card of its own (Settings > Other peripherals > PCMCIA).  The index
 * register is at the base, the data register after it; the base is 0x3E0 or
 * 0x3E2 (the INTR pin strap).  The IRQ pins are ISA IRQs 3, 4, 5, 7, 9-12, 14
 * and 15.
 *
 * Authors:    Miran Grca, <mgrca8@gmail.com>
 *
 *             Copyright 2026 Miran Grca.
 *
 *             Released under the GNU General Public License version 2 or
 *             later.  See COPYING for more information.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/timer.h>
#include <86box/pcmcia.h>
#include <86box/pcic_exca.h>
#include <86box/plat_unused.h>

#ifdef ENABLE_VG469_LOG
int vg469_do_log = ENABLE_VG469_LOG;

static void
vg469_log(const char *fmt, ...)
{
    va_list ap;

    if (vg469_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define vg469_log(fmt, ...)
#endif

#define VG469_IDENT       0x80     /* bits 7:6 = 10 */
#define VG469_STEP_B      0x03
#define VG469_STEP_C      0x04
#define VG469_VADEM       0x8d

#define REG_GCR           0x1e     /* Global Control */
#define REG_VSENSE        0x1f     /* Card Voltage Sense */
#define REG_VSEL          0x2f     /* Card Voltage Select */
#define REG_UNIQUE        0x38     /* 0x38-0x3F: socket A's unique registers */
#define REG_MISC          0x3a     /* Miscellaneous */
#define REG_GPIO          0x3b
#define REG_EXTMODE       0x3c     /* Extended Mode A */

#define GCR_WRITE_BACK    0x04
#define MISC_VADEMREV     0x40
#define EXTMODE_CSTEP     0x10
#define EXTMODE_VSENSE    0x04
#define VSEL_VCC_MASK     0x03
#define VSEL_VCC_RESERVED 0x02
#define VSEL_STICKY       0x0c
#define VSEL_WRITABLE     0xaf

typedef struct vg469_t {
    exca_t   exca; /* first: exca_t * and vg469_t * are the same */
    uint16_t base;
    int      valid;    /* an index has been written since reset */
    int      seq;      /* 1: 0x0E was the last access */
    int      unlocked; /* the unique registers are accessible (UNLOCK) */
    uint8_t  idrw;     /* revision D3, while UNLOCK = 1 and VADEMREV = 0 */
    uint8_t  gcr;
    uint8_t  vsel[EXCA_SOCKETS];
    uint8_t  uniq[EXCA_SOCKETS][8]; /* 0x38-0x3F, 0x78-0x7F */
} vg469_t;

static int
vg469_ident(vg469_t *dev)
{
    const uint8_t misc = dev->uniq[0][REG_MISC - REG_UNIQUE];

    if (dev->unlocked && (misc & MISC_VADEMREV))
        return VG469_VADEM;

    return VG469_IDENT | ((dev->unlocked && !(misc & MISC_VADEMREV)) ? dev->idrw : 0) |
           ((dev->uniq[0][REG_EXTMODE - REG_UNIQUE] & EXTMODE_CSTEP) ? VG469_STEP_C : VG469_STEP_B);
}

static int
vg469_reg_read(exca_t *exca, UNUSED(int s), int r)
{
    return (r == EXCA_IDENT) ? vg469_ident((vg469_t *) exca) : -1;
}

static int
vg469_vcc_gate(const exca_t *exca, int s)
{
    const vg469_t *dev = (const vg469_t *) exca;

    return (dev->vsel[s] & VSEL_VCC_MASK) != VSEL_VCC_RESERVED;
}

/* The voltage limits are cleared by a card coming or going. */
static void
vg469_card_changed(exca_t *exca, int s)
{
    ((vg469_t *) exca)->vsel[s] &= ~VSEL_STICKY;
}

static const exca_chip_t vg469_chip = {
    .name         = "VG-469",
    .ident        = VG469_IDENT | VG469_STEP_B,
    .chip_info    = 0x00,
    .status_set   = 0x80, /* GPI */
    .irq_levels   = 0xdeb8, /* IRQ 3, 4, 5, 7, 9-12, 14, 15 */
    .flags        = EXCA_SW_IRQ,
    .reg_read     = vg469_reg_read,
    .vcc_gate     = vg469_vcc_gate,
    .card_changed = vg469_card_changed
};

static uint8_t
vg469_data_read(vg469_t *dev)
{
    const int idx = dev->exca.index;
    const int s   = idx >> 6;
    const int r   = idx & 0x3f;

    if (s >= EXCA_SOCKETS)
        return 0xff;

    switch (r) {
        case REG_GCR:
            return dev->gcr;

        case REG_VSENSE:
            return (dev->uniq[0][REG_EXTMODE - REG_UNIQUE] & EXTMODE_VSENSE) ? 0x0f : 0x00;

        case REG_VSEL:
            return dev->vsel[s] & VSEL_WRITABLE;

        case EXCA_CSC:
            if (dev->gcr & GCR_WRITE_BACK)
                return dev->exca.reg[s][EXCA_CSC];
            break;

        default:
            if (r >= REG_UNIQUE) {
                if (!dev->unlocked)
                    return 0xff;
                if (r == REG_MISC)
                    return (dev->uniq[0][REG_MISC - REG_UNIQUE] & 0x7f) | 0x80;
                return dev->uniq[s][r - REG_UNIQUE];
            }
            break;
    }

    return exca_read(&dev->exca, 1);
}

static void
vg469_data_write(vg469_t *dev, uint8_t val)
{
    const int idx = dev->exca.index;
    const int s   = idx >> 6;
    const int r   = idx & 0x3f;

    if (s >= EXCA_SOCKETS)
        return;

    switch (r) {
        case EXCA_IDENT:
            if (dev->unlocked)
                dev->idrw = val & 0x08;
            break;

        case EXCA_CSC:
            if (dev->gcr & GCR_WRITE_BACK) {
                dev->exca.reg[s][EXCA_CSC] &= ~val;
                if (!(dev->exca.reg[s][EXCA_CSC] & EXCA_CSC_DETECT))
                    dev->exca.sock[s].sw_irq = 0;
                exca_irq_refresh(&dev->exca);
            }
            break;

        case EXCA_MISC1:
            /* Software card detect interrupt: only with the enable set. */
            if (!(dev->exca.reg[s][EXCA_CSCINT] & EXCA_CSC_DETECT))
                val &= ~0x20;
            exca_write(&dev->exca, 1, val);
            break;

        case REG_GCR:
            dev->gcr = val & 0x0f;
            break;

        case REG_VSENSE:
            break;

        case REG_VSEL:
            dev->vsel[s] = (val & (VSEL_WRITABLE & ~VSEL_STICKY)) | ((dev->vsel[s] | val) & VSEL_STICKY);
            exca_card_power_update(&dev->exca, s);
            break;

        default:
            if (r < REG_UNIQUE)
                exca_write(&dev->exca, 1, val);
            else if (dev->unlocked) {
                if (r == REG_MISC) {
                    dev->uniq[0][REG_MISC - REG_UNIQUE] = val;
                    if (!(val & 0x80))
                        dev->unlocked = 0;
                } else {
                    if (r == REG_GPIO)
                        val &= 0xfe; /* no Plug and Play */
                    dev->uniq[s][r - REG_UNIQUE] = val;
                }
            }
            break;
    }
}

static uint8_t
vg469_read(uint16_t port, void *priv)
{
    vg469_t *dev = (vg469_t *) priv;

    dev->seq = 0;
    if (!dev->valid)
        return 0xff;
    if (!(port & 1))
        return dev->exca.index;
    return vg469_data_read(dev);
}

static void
vg469_write(uint16_t port, uint8_t val, void *priv)
{
    vg469_t *dev = (vg469_t *) priv;

    if (port & 1) {
        dev->seq = 0;
        if (dev->valid)
            vg469_data_write(dev, val);
        return;
    }

    if (dev->seq && (val == 0x37)) {
        vg469_log("VG-469: unique registers unlocked\n");
        dev->unlocked = 1;
        dev->seq      = 0;
    } else
        dev->seq = (val == 0x0e);

    dev->valid = 1;
    exca_write(&dev->exca, 0, val);
}

static void
vg469_reset(void *priv)
{
    vg469_t *dev = (vg469_t *) priv;

    dev->valid    = 0;
    dev->seq      = 0;
    dev->unlocked = 0;
    dev->idrw     = 0;
    dev->gcr      = 0;
    memset(dev->vsel, 0, sizeof(dev->vsel));
    memset(dev->uniq, 0, sizeof(dev->uniq));
    exca_reset(&dev->exca);
}

static void *
vg469_init(const device_t *info)
{
    vg469_t *dev = (vg469_t *) calloc(1, sizeof(vg469_t));

    dev->base = info->local ? 0x3e0 : (uint16_t) device_get_config_hex16("base");
    exca_init(&dev->exca, &vg469_chip, dev);
    io_sethandler(dev->base, 2, vg469_read, NULL, NULL, vg469_write, NULL, NULL, dev);
    return dev;
}

static void
vg469_close(void *priv)
{
    vg469_t *dev = (vg469_t *) priv;

    io_removehandler(dev->base, 2, vg469_read, NULL, NULL, vg469_write, NULL, NULL, dev);
    exca_close(&dev->exca);
    free(dev);
}

static const device_config_t vg469_config[] = {
    // clang-format off
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = "",
        .default_int    = 0x3e0,
        .file_filter    = "",
        .spinner        = { 0 },
        .selection      = {
            { .description = "3E0h-3E1h", .value = 0x3e0 },
            { .description = "3E2h-3E3h", .value = 0x3e2 },
            { .description = ""                          }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t pcic_vg469_device = {
    .name          = "Vadem VG-469 PC Card controller",
    .internal_name = "pcic_vg469",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = vg469_init,
    .close         = vg469_close,
    .reset         = vg469_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = vg469_config
};

/* On a board, at 0x3E0 (the Siemens Simatic OP47). */
const device_t pcic_vg469_onboard_device = {
    .name          = "Vadem VG-469 PC Card controller",
    .internal_name = "pcic_vg469_onboard",
    .flags         = DEVICE_ISA,
    .local         = 1,
    .init          = vg469_init,
    .close         = vg469_close,
    .reset         = vg469_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
