/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Handling of the SCSI controllers.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *          TheCollector1995, <mariogplayer@gmail.com>
 *          Marcos Alves
 *
 *          Copyright 2016-2018 Miran Grca.
 *          Copyright 2017-2018 Fred N. van Kempen.
 *          Copyright 2026      Marcos Alves.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/hdc.h>
#include <86box/hdd.h>
#include <86box/plat.h>
#include <86box/scsi.h>
#include <86box/firewire.h>
#include <86box/sound.h>
#include <86box/scsi_cei3plus.h>
#include <86box/scsi_device.h>
#include <86box/cdrom.h>
#include <86box/rdisk.h>
#include <86box/scsi_disk.h>
#include <86box/scsi_aha154x.h>
#include <86box/scsi_aha1740.h>
#include <86box/scsi_aic6360.h>
#include <86box/scsi_aic7xxx.h>
#include <86box/scsi_buslogic.h>
#include <86box/scsi_maynard.h>
#include <86box/scsi_ncr5380.h>
#include <86box/scsi_ncr53c8xx.h>
#include <86box/scsi_pcscsi.h>
#include <86box/scsi_qlogic.h>
#include <86box/scsi_spock.h>
#include <86box/scsi_tmc950.h>
#include <86box/scsi_wdatxt.h>
#include <86box/virtio.h>
#include <86box/scsi_pc98.h>
#include <86box/mem.h>
#include <86box/usb.h>
#include <86box/timer.h>
#include <86box/thread.h>
#include <86box/network.h>
#include <86box/pcmcia.h>

int scsi_card_current[SCSI_CARD_MAX] = { 0, 0, 0, 0 };
double scsi_bus_speed[SCSI_BUS_MAX] = { 0.0, 0.0, 0.0, 0.0 };

static uint8_t next_scsi_bus = 0;

typedef const struct {
    const device_t *device;
} SCSI_CARD;

static SCSI_CARD scsi_cards[] = {
    // clang-format off
    { &device_none,              },
    { &device_internal,          },
    /* ISA */
    { &scsi_tmc840_device,       },
    { &scsi_tmc850m_device,      },
    { &scsi_st01_device,         },
    { &scsi_lcs6821n_device,     },
    { &scsi_rt1000b_device,      },
    { &scsi_t128_device,         },
    { &scsi_t130_device,         },
    { &scsi_t130b_device,        },
    { &scsi_wdatxt_device,       },
    { &scsi_cei3plus_device,     },
    /* ISA/Sidecar */
    { &scsi_ls2000_device,       },
    /* ISA16 */
    { &ac520_device,             },
    { &ava1505_device,           },
    { &ava1505a_device,          },
    { &aha1520a_device,          },
    { &aha154xa_device,          },
    { &aha154xb_device,          },
    { &aha154xc_device,          },
    { &aha154xcf_device,         },
    { &aha154xcp_device,         },
    { &buslogic_542b_device,     },
    { &buslogic_542bh_device,    },
    { &buslogic_545s_device,     },
    { &buslogic_545c_device,     },
    { &maynard_wd33c93_device,   },
    { &zipzoom_scsi_device,      },
    /* NEC PC-98 C-BUS */
    { &scsi_pc9801_55_device,    },
    { &scsi_pc9801_92_device,    },
    { &scsi_iodata_sc98_device,  },
    /* EISA */
    { &aha1740_device,           },
    { &aha1740a_device,          },
    { &aha1742a_device,          },
    { &aha1744_device,           },
    { &aha274x_device,           },
    /* MCA */
    { &aha1640_device,           },
    { &buslogic_640a_device,     },
    { &spock_device,             },
    { &tribble_device,           },
    { &ncr53c90a_mca_device,     },
    { &scsi_rt1000mc_device,     },
    { &scsi_t228_device,         },
    /* VLB */
    { &buslogic_445s_device,     },
    { &buslogic_445c_device,     },
    /* PCI */
    { &aha2940_pci_device,       },
    { &aha2940u_pci_device,      },
    { &aha2944uw_pci_device,     },
    { &aha2940u2w_pci_device,    },
    { &aha3950u2_pci_device,     },
    { &am53c974_pci_device,      },
    { &am53c974a_pci_device,     },
    { &buslogic_958d_pci_device, },
    { &ncr53c810_pci_device,     },
    { &ncr53c815_pci_device,     },
    { &ncr53c820_pci_device,     },
    { &ncr53c825a_pci_device,    },
    { &ncr53c860_pci_device,     },
    { &ncr53c875_pci_device,     },
    { &ncr53c895_pci_device,     },
    { &isp1020a_device,          },
    { &qla1040b_device,          },
    { &qla1080_device,           },
    { &qla1240_device,           },
    { &qla1280_device,           },
    { &qla12160a_device,         },
    { &dc390_pci_device,         },
    { &virtio_scsi_device,       },
    { NULL,                      },
    // clang-format on
};

void
scsi_reset(void)
{
    next_scsi_bus = 0;
}

uint8_t
scsi_get_bus(void)
{
    uint8_t ret = next_scsi_bus;

    if (next_scsi_bus >= SCSI_BUS_MAX)
        return 0xff;

    next_scsi_bus++;

    return ret;
}

int
scsi_card_available(int card)
{
    if (scsi_cards[card].device)
        return (device_available(scsi_cards[card].device));

    return 1;
}

const device_t *
scsi_card_getdevice(int card)
{
    return (scsi_cards[card].device);
}

int
scsi_card_has_config(int card)
{
    if (!scsi_cards[card].device)
        return 0;

    return (device_has_config(scsi_cards[card].device) ? 1 : 0);
}

const char *
scsi_card_get_internal_name(int card)
{
    return device_get_internal_name(scsi_cards[card].device);
}

int
scsi_card_get_from_internal_name(char *s)
{
    int c = 0;

    while (scsi_cards[c].device != NULL) {
        if (!strcmp(scsi_cards[c].device->internal_name, s))
            return c;
        c++;
    }

    return 0;
}

void
scsi_card_init(void)
{
    int max = SCSI_CARD_MAX;

    /* Do not initialize any controllers if we have do not have any SCSI
           bus left. */
    if (max > 0) {
        for (int i = 0; i < max; i++) {
            if ((scsi_card_current[i] > SCSI_CARD_INTERNAL) && scsi_cards[scsi_card_current[i]].device)
                device_add_inst(scsi_cards[scsi_card_current[i]].device, i + 1);
        }
    }
}

void
scsi_bus_set_speed(uint8_t bus, double speed)
{
    scsi_bus_speed[bus] = speed;
}

double
scsi_bus_get_speed(uint8_t bus)
{
    return scsi_bus_speed[bus];
}

/* The buses a device takes, read with its instance's configuration: a SCSI
   card one unless it says otherwise, anything else none unless it does. */
static int
scsi_plan_buses(const device_t *dev, int inst, int is_card)
{
    int buses = is_card;

    if ((dev != NULL) && (dev->scsi_buses != NULL)) {
        device_context_inst(dev, inst);
        buses = (int) dev->scsi_buses(dev);
        device_context_restore();
    }

    return (dev != NULL) ? buses : 0;
}

static void
scsi_plan_take(bus_owner_t owners[SCSI_BUS_MAX], int *next, int buses, const device_t *dev, int inst, int onboard)
{
    for (int i = 0; (i < buses) && (*next < SCSI_BUS_MAX); i++, (*next)++) {
        owners[*next].device   = dev;
        owners[*next].instance = inst;
        owners[*next].onboard  = onboard;
    }
}

int
scsi_plan(bus_owner_t owners[SCSI_BUS_MAX], int mach, const int snd[], const int net[], const int scsi[], int msd, int fw_msd, const int pccard[])
{
    const machine_t *m    = &machines[mach];
    int              next = 0;

    memset(owners, 0, SCSI_BUS_MAX * sizeof(bus_owner_t));

    /* In the order they start, each taking the next bus: the machine's own
       SCSI, its sound, the sound cards, the network cards (the PCnet-SCSI),
       the SCSI cards, the USB mass storage device, then the SCSI PC Cards
       in socket order. The machine's own SCSI is only there when the
       Internal entry is chosen for the first card. */
    if ((scsi[0] == SCSI_CARD_INTERNAL) && (m->scsi_device != NULL))
        scsi_plan_take(owners, &next, scsi_plan_buses(m->scsi_device, 1, 1), m->scsi_device, 1, 1);
    if ((snd[0] == SOUND_INTERNAL) && (m->snd_device != NULL))
        scsi_plan_take(owners, &next, scsi_plan_buses(m->snd_device, 1, 0), m->snd_device, 1, 1);
    for (int i = 0; i < SOUND_CARD_MAX; i++) {
        if (snd[i] > SOUND_INTERNAL) {
            const device_t *dev = sound_card_getdevice(snd[i]);

            scsi_plan_take(owners, &next, scsi_plan_buses(dev, i + 1, 0), dev, i + 1, 0);
        }
    }
    for (int i = 0; i < NET_CARD_MAX; i++) {
        if (net[i] > NET_INTERNAL) {
            const device_t *dev = network_card_getdevice(net[i]);

            scsi_plan_take(owners, &next, scsi_plan_buses(dev, i + 1, 0), dev, i + 1, 0);
        }
    }
    for (int i = 0; i < NET_CARD_MAX; i++) {
        if (net[i] > NET_INTERNAL) {
            const device_t *dev = network_card_getdevice(net[i]);

            scsi_plan_take(owners, &next, scsi_plan_buses(dev, i + 1, 0), dev, i + 1, 0);
        }
    }
    for (int i = 0; i < SCSI_CARD_MAX; i++) {
        if (scsi[i] > SCSI_CARD_INTERNAL) {
            const device_t *dev = scsi_card_getdevice(scsi[i]);

            scsi_plan_take(owners, &next, scsi_plan_buses(dev, i + 1, 1), dev, i + 1, 0);
        }
    }
    if (msd > 0)
        scsi_plan_take(owners, &next, 1, usb_msd_get_device(msd), 1, 0);
    if (fw_msd > 0)
        scsi_plan_take(owners, &next, 1, firewire_msd_get_device(fw_msd), 1, 0);

    for (int s = 0; s < PCMCIA_SOCKETS; s++) {
        if (pcmcia_card_is_scsi(pccard[s])) {
            const device_t *dev = pcmcia_card_get_device(pccard[s]);

            scsi_plan_take(owners, &next, 1, dev, s + 1, 0);
        }
    }

    return next;
}

/* Whether the machine took as many buses as the plan gives, which the
   settings show: a device taking a bus without saying so in its
   scsi_buses() turns up here. */
void
scsi_plan_check(void)
{
    bus_owner_t owners[SCSI_BUS_MAX];
    int         net[NET_CARD_MAX];
    int         pccard[PCMCIA_SOCKETS];

    for (int i = 0; i < NET_CARD_MAX; i++)
        net[i] = net_cards_conf[i].device_num;

    for (int s = 0; s < PCMCIA_SOCKETS; s++)
        pccard[s] = ((pcmcia_controller_type != PCMCIA_CONTROLLER_NONE) && (s < pcmcia_socket_count())) ? pcmcia_card_type[s] : 0;

    const int planned = scsi_plan(owners, machine, sound_card_current, net, scsi_card_current, usb_msd_type, firewire_msd_type, pccard);

    if (planned != next_scsi_bus)
        warning("SCSI: the machine has %i buses, but the settings show %i\n", next_scsi_bus, planned);
}

const char *
scsi_bus_get_controller_internal_name(uint8_t bus)
{
    bus_owner_t owners[SCSI_BUS_MAX];
    int         net[NET_CARD_MAX];
    int         pccard[PCMCIA_SOCKETS];

    for (int i = 0; i < NET_CARD_MAX; i++)
        net[i] = net_cards_conf[i].device_num;

    for (int s = 0; s < PCMCIA_SOCKETS; s++)
        pccard[s] = ((pcmcia_controller_type != PCMCIA_CONTROLLER_NONE) && (s < pcmcia_socket_count())) ? pcmcia_card_type[s] : 0;

    const int planned = scsi_plan(owners, machine, sound_card_current, net, scsi_card_current, usb_msd_type, firewire_msd_type, pccard);
    if ((bus < planned) && (owners[bus].device != NULL))
        return owners[bus].device->internal_name;

    return NULL;
}
