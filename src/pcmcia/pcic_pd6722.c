/*
 * 86Box       A hypervisor and IBM PC system emulator.
 *
 *             The PC Card controller: a Cirrus Logic CL-PD6722 (Intel
 *             82365SL compatible) on ISA at 0x3E0, two sockets.  From
 *             MegaPPBox, where it is the PC Card slots of the Merit MAXX I/O
 *             board; here it is also a card of its own (Settings > Other
 *             peripherals > PCMCIA), with the cards in pcmcia.c's list in
 *             its sockets.  The register set is pcic_exca.c's.
 *
 * ---------------------------------------------------------------------------
 *
 * On the MAXX: its I/O cards carry a "PCMCIA connector" (90003007, board
 * identification) -- the "PC CARD SLOTS" of the MAXX service manuals -- used
 * for the TournaMAXX / MegaNET modem, for flash cards (books export, ad
 * screens) and for updates (/etc/init.d/update.pcmcia).  The software finds
 * the controller the way PC laptops of the day did:
 *
 *   - DOS MAXX 1st loads CardSoft with SSCIRRUS.EXE, the Cirrus socket
 *     services;
 *   - the Linux releases load pcmcia_core + i82365 + ds and start cardmgr
 *     (/etc/sysconfig/pcmcia: PCIC=i82365).  Without a controller the i82365
 *     probe fails, cardmgr has nothing to manage, and the boot reports the
 *     errors; /sbin/modemdetect.sh then takes the path meant for the later
 *     Force cabinets ("Detecting Force modem") instead of the MAXX one.
 *
 * What a driver identifies this chip by:
 *
 *   0x00  revision, 0x83 (82365SL step B, which the PD67xx reports; Linux
 *         wants bits 6:4 clear before it believes an interrupt is ours)
 *   0x1F  chip information: bit 5 set = two sockets
 *   0x16  bit 5, the 82365 software interrupt (Linux's i82365 IRQ scan)
 *
 * Its IRQ pins are ISA IRQs 3-15.
 *
 * Authors:    Marcos Alves
 *
 *             Copyright 2026 Marcos Alves.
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

#define PCIC_BASE    0x3e0

#define PD6722_IDENT 0x83
#define PD6722_INFO  0x20 /* dual socket, revision 0 */

static const exca_chip_t pd6722_chip = {
    .name       = "CL-PD6722",
    .ident      = PD6722_IDENT,
    .chip_info  = PD6722_INFO,
    .status_set = 0x00,
    .irq_levels = 0xfff8, /* IRQ 3-15 */
    .flags      = EXCA_SW_IRQ,
};

static uint8_t
pcic_read(uint16_t port, void *priv)
{
    return exca_read((exca_t *) priv, port);
}

static void
pcic_write(uint16_t port, uint8_t val, void *priv)
{
    exca_write((exca_t *) priv, port, val);
}

static void
pcic_reset(void *priv)
{
    exca_reset((exca_t *) priv);
}

static void *
pcic_init(UNUSED(const device_t *info))
{
    exca_t *dev = (exca_t *) calloc(1, sizeof(exca_t));

    exca_init(dev, &pd6722_chip, NULL);
    io_sethandler(PCIC_BASE, 2, pcic_read, NULL, NULL, pcic_write, NULL, NULL, dev);
    return dev;
}

static void
pcic_close(void *priv)
{
    exca_t *dev = (exca_t *) priv;

    exca_close(dev);
    free(dev);
}

const device_t pcic_pd6722_device = {
    .name          = "Cirrus Logic CL-PD6722 PC Card controller",
    .internal_name = "pcic_pd6722",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = pcic_init,
    .close         = pcic_close,
    .reset         = pcic_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
