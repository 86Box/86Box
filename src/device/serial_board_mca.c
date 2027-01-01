/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          IBM Dual Async Adapter/A: two serial ports on a Micro Channel
 *          card for the IBM PS/2, POS ID EEFFh.
 *
 *          Each port can be put at one of the eight "SERIAL n" addresses of
 *          the PS/2. SERIAL 1 and 2 are COM1 and COM2 of a PC. SERIAL 3 to 8
 *          exist on Micro Channel machines only and are not at the addresses
 *          ISA software uses for COM3 and COM4.
 *
 *          Why this exists: the Mopar Diagnostic System, a PS/2 Model 80
 *          with an IBM Image Adapter/A (see vid_ibm_ia.c), has this card. Its
 *          software relies on both ports, which IBM's service manual for the
 *          machine (IBM 7785) assigns to SERIAL 3 and SERIAL 4:
 *
 *          - its driver FASTCOMM.SYS uses SERIAL 3 (3220h), where the vehicle
 *            tester DRB II is connected. It fails without a port there, and
 *            DOS then loads the next driver over low memory;
 *          - its program WAKEUP reads the ring indicator of SERIAL 4
 *            (3228h), which comes from a box that switches the machine on
 *            when the telephone rings. Where there is no port that reads as
 *            FFh, which looks like a call.
 *
 *          How it works: the setup program of the PS/2 stores the choice of
 *          addresses in POS register 2 of the card, and the machine's BIOS
 *          writes it there at every start. This file turns that value into
 *          addresses and interrupts and moves the ports there. The ports
 *          themselves are the ordinary ones of 86Box (serial_ns8250.c), so
 *          what is connected to them is chosen in the settings as for any COM
 *          port.
 *
 *          The register values are from IBM's adapter description file
 *          @EEFF.ADF. What they do was checked in December 2026 on the card
 *          of a Mopar Diagnostic System.
 *
 * Authors: shadwolf-labs, written with Claude (Anthropic).
 *
 *          Copyright 2026 shadwolf-labs.
 */
#include <stdint.h>
#include <stdlib.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mca.h>
#include <86box/plat_unused.h>
#include <86box/char.h>
#include <86box/timer.h>
#include <86box/serial.h>

#define POS_ID 0xeeff

/* POS register 2 (I/O port 102h) */
#define POS2_ENABLE        0x01 /* 0: the card is switched off */
#define POS2_PORT_1_SHIFT  1    /* bits 1-3: SERIAL 1 to 8 for connector 1 */
#define POS2_PORT_2_SHIFT  4    /* bits 4-6: the same for connector 2 */
#define POS2_PORT_MASK     0x07
#define POS2_PORT_2_ENABLE 0x80 /* 0: connector 2 is switched off */

/* The card takes COM3 and COM4 of 86Box. This only names the connection in the
   settings: the address the PC sees is chosen in its own setup program. */
#define FIRST_COM 2

typedef struct mca_serial_t {
    uint8_t   pos2;    /* POS register 2 */
    serial_t *uart[2]; /* one for each connector */
    uint16_t  io[2];   /* where the ports are, or 0 */
} mca_serial_t;

/* SERIAL 1 to 8. All but the first share interrupt 3. */
static const struct {
    uint16_t address;
    uint8_t  irq;
} serial_ports[8] = {
    { 0x03f8, 4 },
    { 0x02f8, 3 },
    { 0x3220, 3 },
    { 0x3228, 3 },
    { 0x4220, 3 },
    { 0x4228, 3 },
    { 0x5220, 3 },
    { 0x5228, 3 }
};

/* These share the addresses of the ports and only report every access to the
   Micro Channel ("card selected feedback", which the PC reads at port 91h). The
   port chips answer the access; FFh leaves their answer as it is. */
static uint8_t
mca_serial_selected_read(UNUSED(uint16_t port), UNUSED(void *priv))
{
    mca_feedback_set();
    return 0xff;
}

static void
mca_serial_selected_write(UNUSED(uint16_t port), UNUSED(uint8_t val), UNUSED(void *priv))
{
    mca_feedback_set();
}

/* Put the ports where POS register 2 says, or take them off the bus. */
static void
mca_serial_update(mca_serial_t *dev)
{
    const uint8_t pos2 = dev->pos2;
    int           port[2];

    port[0] = (pos2 >> POS2_PORT_1_SHIFT) & POS2_PORT_MASK;
    port[1] = (pos2 >> POS2_PORT_2_SHIFT) & POS2_PORT_MASK;

    /* Both are taken off before one is put back, as they can be at the same
       address. */
    for (int i = 0; i < 2; i++) {
        serial_remove(dev->uart[i]);
        if (dev->io[i])
            io_removehandler(dev->io[i], 8, mca_serial_selected_read, NULL, NULL,
                             mca_serial_selected_write, NULL, NULL, dev);
        dev->io[i] = 0;
    }

    for (int i = 0; i < 2; i++) {
        if (!dev->uart[i])
            continue;

        if (!(pos2 & POS2_ENABLE) || ((i == 1) && !(pos2 & POS2_PORT_2_ENABLE))) {
            /* serial_remove() only stops I/O decoding. Release this UART's
               interrupt without disturbing another port sharing the line. */
            serial_irq(dev->uart[i], 0xff);
            continue;
        }

        /* serial_setup() skips COM ports disabled in Settings. Only report
           card selected feedback where the UART actually responds. */
        serial_setup(dev->uart[i], serial_ports[port[i]].address, serial_ports[port[i]].irq);
        dev->io[i] = dev->uart[i]->base_address;
        if (dev->io[i])
            io_sethandler(dev->io[i], 8, mca_serial_selected_read, NULL, NULL,
                          mca_serial_selected_write, NULL, NULL, dev);
    }
}

/* The PC reads the card's ID at ports 100h and 101h and its settings above. */
static uint8_t
mca_serial_pos_read(uint16_t port, void *priv)
{
    const mca_serial_t *dev = (mca_serial_t *) priv;

    /* The card does not look at the third address bit. */
    switch (port & 3) {
        case 0:
            return POS_ID & 0xff;
        case 1:
            return POS_ID >> 8;
        case 2:
            return dev->pos2;
        default: /* not used */
            return 0xff;
    }
}

static void
mca_serial_pos_write(uint16_t port, uint8_t val, void *priv)
{
    mca_serial_t *dev = (mca_serial_t *) priv;

    if ((port & 3) != 2) /* the only one that can be written */
        return;

    dev->pos2 = val;
    mca_serial_update(dev);
}

/* "Card selected feedback": whether the card answers at all. */
static uint8_t
mca_serial_feedback(void *priv)
{
    const mca_serial_t *dev = (mca_serial_t *) priv;

    return dev->io[0] || dev->io[1];
}

/* A reset of the channel switches the card off until the BIOS sets it up. */
static void
mca_serial_reset(void *priv)
{
    mca_serial_t *dev = (mca_serial_t *) priv;

    dev->pos2 = 0;
    mca_serial_update(dev);
}

static void *
mca_serial_init(UNUSED(const device_t *info))
{
    mca_serial_t *dev = (mca_serial_t *) calloc(1, sizeof(mca_serial_t));

    if (dev == NULL)
        return NULL;

    for (int i = 0; i < 2; i++) {
        serial_set_next_inst(FIRST_COM + i);
        dev->uart[i] = (serial_t *) device_add_inst(&ns16550_device, FIRST_COM + i + 1);
    }

    /* A new port starts at the ISA address of its COM number. */
    mca_serial_update(dev);
    mca_add(mca_serial_pos_read, mca_serial_pos_write, mca_serial_feedback, mca_serial_reset, dev);

    return dev;
}

/* The ports are devices of their own and are closed separately. */
static void
mca_serial_close(void *priv)
{
    free(priv);
}

const device_t ibm_mca_serial_device = {
    .name          = "IBM Dual Async Adapter/A",
    .internal_name = "ibm_mca_serial",
    .flags         = DEVICE_MCA,
    .local         = 0,
    .init          = mca_serial_init,
    .close         = mca_serial_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
