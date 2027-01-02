/* NEC PC-98 onboard printer: its 8255 at 40h-46h and, on the later boards,
 * the extended interface at 0140h-014Eh. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/io.h>
#include <86box/lpt.h>
#include <86box/m_pc98.h>
#include <86box/ppi.h>
#include <86box/plat_unused.h>

/* Printer 8255 port B (42h), the system-type register. */
#define PC98_PRN_B_FIXED 0x80u /* D7 reads as 1, D6 as 0 */
#define PC98_PRN_B_MOD   0x20u /* system clock family: 1 = 8 MHz */
#define PC98_PRN_B_SW13  0x10u
#define PC98_PRN_B_SW18  0x08u
#define PC98_PRN_B_BSY   0x04u /* printer BUSY input, active low */
#define PC98_PRN_B_ACPU  0x02u /* V30 or V30-compatible mode */

struct pc98_lpt_t {
    pc98_model_t model;
    lpt_t       *port; /* the host backend on LPT1 */
    i8255_t      ppi;
    uint8_t      quiet; /* suppress pin callbacks during reset */
    uint8_t      dsw1;
    uint8_t      acpu;
    uint8_t      strobe_masked; /* PSTM, system PPI port C bit 6 */
    /* IEEE 1284 printer interface, see pc98_xprn_in(). */
    uint8_t      xprn_mode;   /* 0149h */
    uint8_t      xprn_ecp[3]; /* 014Bh, 014Dh, 014Eh */
};

static void
pc98_lpt_update_strobe(pc98_lpt_t *d)
{
    if (!d->port)
        return;
    /* PC7 is the raw active-low PSTB pin; system PC6 forces it inactive.
     * The common host backend uses IBM's inverted STROBE control bit. */
    int     inhibited = (d->ppi.control & 0x08u) || d->strobe_masked;
    uint8_t control   = (inhibited || (d->ppi.output[2] & 0x80u)) ? 0x0c : 0x0d;
    lpt_write(2, control, d->port);
}

void
pc98_lpt_set_strobe_mask(pc98_lpt_t *d, int masked)
{
    d->strobe_masked = !!masked;
    pc98_lpt_update_strobe(d);
}

void
pc98_lpt_set_switches(pc98_lpt_t *d, uint8_t dsw1)
{
    d->dsw1 = dsw1;
}

void
pc98_lpt_set_acpu(pc98_lpt_t *d, int active)
{
    d->acpu = active ? PC98_PRN_B_ACPU : 0;
}

/* IEEE 1284 printer interface, 0140h-014Eh.  The same printer
 * connector as the 8255 port at 40h-46h, with IEEE 1284 registers: 140h data,
 * 141h status and 142h control as on an IBM parallel port, and 14Bh-14Eh
 * ECP-style registers.  149h bit 4 selects the extended mode ("Undocumented
 * PC-9801", as NP2kai's io/printif.c cites it).  The BIOS uses it only once
 * it has switched to it (0:0458h bit 2): 149h <- 10h, 14Eh <- 00h,
 * 142h <- 04h (bank 6 offsets 5D07h-5D19h), then data to 140h, STROBE through
 * 142h (05h, 04h) and BUSY from 141h (offsets 5C5Bh, bank 7 offset 5F1Ah);
 * the ITF announces the interface with 0:0458h bit 1 and 0:05B3h bit 7
 * (F800:1AF8; Ap2 ITF 1825h, An bank 4 34E3h).  Windows 98 installs its
 * "36pin Parallel Interface" from the latter.  All offsets but the last two
 * are the BX4's.  On a real
 * PC-9821Xe10 at the DOS prompt the MiSTer PC-9821 core read 149h = 00h and
 * 140h-14Bh = FFh (docs/probes/PORTS.TXT): until bit 4 is set the other
 * registers do not answer.  The ECP registers are kept, with 14Eh bits 1-0
 * reading 01b (FIFO empty) as NP2kai has them; the ECP FIFO is not modelled.
 * UNDOCUMENTED 9801/9821 (io_prn.txt) lists the Ap2 among the machines without
 * ECP mode, where selecting it (011b) leaves 14Eh bits 7-5 unchanged. */
static uint8_t
pc98_xprn_in(uint16_t port, void *priv)
{
    const pc98_lpt_t *d = (const pc98_lpt_t *) priv;

    if (port == 0x0149)
        return d->xprn_mode;
    if (!(d->xprn_mode & 0x10u))
        return 0xff;
    switch (port) {
        case 0x0140:
        case 0x0141:
        case 0x0142:
            return d->port ? lpt_read(port - 0x0140, d->port) : 0xff;
        case 0x014b:
            return d->xprn_ecp[0];
        case 0x014d:
            return d->xprn_ecp[1];
        case 0x014e:
            return (uint8_t) ((d->xprn_ecp[2] & 0xfcu) | 0x01u);
        default:
            return 0xff;
    }
}

static void
pc98_xprn_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_lpt_t *d = (pc98_lpt_t *) priv;

    if (port == 0x0149) {
        d->xprn_mode = val;
        return;
    }
    if (!(d->xprn_mode & 0x10u))
        return;
    switch (port) {
        case 0x0140:
        case 0x0142:
            if (d->port)
                lpt_write(port - 0x0140, val, d->port);
            break;
        case 0x014b:
            d->xprn_ecp[0] = val;
            break;
        case 0x014d:
            d->xprn_ecp[1] = val;
            break;
        case 0x014e:
            if (((val & 0xe0u) == 0x60u) && !pc98_has(d->model, PC98_FEAT_ECP))
                val = (uint8_t) ((d->xprn_ecp[2] & 0xe0u) | (val & 0x1fu));
            d->xprn_ecp[2] = val;
            break;
        default:
            break;
    }
}

/* Nothing drives ports A and C, so they read high as inputs. */
static uint8_t
pc98_lpt_open_in(UNUSED(void *priv))
{
    return 0xff;
}

static uint8_t
pc98_lpt_port_b_in(void *priv)
{
    const pc98_lpt_t *d = (const pc98_lpt_t *) priv;

    /* Port B (42h) is the system-type register:
     *   D7 = 1, D6 = 0, D5 = MOD, D4 = SW13, D3 = SW18,
     *   D2 = BSY, D1 = ACPU, D0 = 0
     * MOD is the system clock family (0: 10 MHz, 1: 8 MHz) and
     * selects the PIT input clock: the 8 MHz position clocks it at
     * X1/16 (1.9968 MHz), the 10 MHz position at X1/13 (2.4576 MHz).
     * Both follow the selected CPU clock, so the firmware's timing
     * constants match the PIT it is actually counting.  BSY is the
     * printer BUSY input and is active low, so no printer reads as
     * not busy. The DA ITF checks ACPU before entering V mode, so
     * it must follow the F0h latch rather than the physical switch. */
    return (uint8_t) (PC98_PRN_B_FIXED |
                      ((pc98_pit_clock(d->model) == PC98_PIT_CLOCK_8M) ? PC98_PRN_B_MOD : 0u) |
                      ((cpu_s && (cpu_s->cpu_type < CPU_286)) ? PC98_PRN_B_ACPU : d->acpu) |
                      ((!d->port || (lpt_read_status(d->port) & 0x80u)) ? PC98_PRN_B_BSY : 0u) |
                      ((d->dsw1 & PC98_SW1_3) ? PC98_PRN_B_SW13 : 0u) |
                      ((d->dsw1 & PC98_SW1_8) ? PC98_PRN_B_SW18 : 0u));
}

static void
pc98_lpt_port_a_out(uint8_t value, void *priv)
{
    pc98_lpt_t *d = (pc98_lpt_t *) priv;

    if (!d->quiet && !(d->ppi.control & 0x10u) && d->port)
        lpt_write(0, value, d->port);
}

static void
pc98_lpt_port_c_out(UNUSED(uint8_t value), void *priv)
{
    pc98_lpt_t *d = (pc98_lpt_t *) priv;

    if (!d->quiet)
        pc98_lpt_update_strobe(d);
}

static uint8_t
pc98_lpt_ppi_in(uint16_t port, void *priv)
{
    return i8255_read(&((pc98_lpt_t *) priv)->ppi, (port - 0x40u) >> 1);
}

static void
pc98_lpt_ppi_out(uint16_t port, uint8_t val, void *priv)
{
    i8255_write(&((pc98_lpt_t *) priv)->ppi, (port - 0x40u) >> 1, val);
}

static void
pc98_lpt_reset(void *priv)
{
    pc98_lpt_t *d = (pc98_lpt_t *) priv;

    d->quiet = 1;
    i8255_reset(&d->ppi);
    d->quiet         = 0;
    d->strobe_masked = 0;
    d->acpu          = 0;
    pc98_lpt_update_strobe(d);
    d->xprn_mode   = 0x00;
    d->xprn_ecp[0] = 0xff;
    d->xprn_ecp[1] = 0x00;
    d->xprn_ecp[2] = 0x01;
}

static void
pc98_lpt_close(void *priv)
{
    free(priv);
}

static void *
pc98_lpt_init(const device_t *info)
{
    pc98_lpt_t *d = (pc98_lpt_t *) calloc(1, sizeof(pc98_lpt_t));

    if (!d)
        return NULL;
    d->model = (pc98_model_t) info->local;

    /* Claim the host LPT slots without installing IBM 378h/278h/3BCh ports.
     * LPT1 is the native printer; further backends have no guest decoder. */
    for (int i = 0; i < PARALLEL_MAX; i++) {
        lpt_t *backend = device_add_inst(&lpt_port_native_device, i + 1);
        if (i == 0)
            d->port = backend;
    }
    lpt_set_next_inst(PARALLEL_MAX);

    i8255_set_priv(&d->ppi, d);
    i8255_set_in(&d->ppi, I8255_PORT_A, pc98_lpt_open_in);
    i8255_set_in(&d->ppi, I8255_PORT_B, pc98_lpt_port_b_in);
    i8255_set_in(&d->ppi, I8255_PORT_C, pc98_lpt_open_in);
    i8255_set_out(&d->ppi, I8255_PORT_A, pc98_lpt_port_a_out);
    i8255_set_out(&d->ppi, I8255_PORT_C, pc98_lpt_port_c_out);

    /* Printer PPI even. */
    for (uint16_t p = 0x40; p <= 0x46; p += 2)
        io_sethandler(p, 1, pc98_lpt_ppi_in, NULL, NULL, pc98_lpt_ppi_out, NULL, NULL, d);
    if (pc98_has(d->model, PC98_FEAT_IEEE1284))
        io_sethandler(0x0140, 15, pc98_xprn_in, NULL, NULL, pc98_xprn_out, NULL, NULL, d);

    pc98_lpt_reset(d);
    return d;
}

const device_t lpt_pc98_device = {
    .name          = "NEC PC-98 Printer Interface",
    .internal_name = "lpt_pc98",
    .flags         = 0,
    .local         = 0, /* pc98_model_t */
    .init          = pc98_lpt_init,
    .close         = pc98_lpt_close,
    .reset         = pc98_lpt_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
