/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          List of the machines, processors and cards, for other programs
 *          that write configurations. See doc/specifications/device-list.md.
 *
 * Authors: lotar
 *
 *          Copyright 2026 lotar.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/cdrom_interface.h>
#include <86box/device_list.h>
#include <86box/fdc_ext.h>
#include <86box/hdc.h>
#include <86box/isamem.h>
#include <86box/isarom.h>
#include <86box/isartc.h>
#include <86box/machine.h>
#include <86box/mouse.h>
#include <86box/timer.h>
#include <86box/network.h>
#include <86box/pcmcia.h>
#include <86box/plat.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/sound.h>
#include <86box/version.h>
#include <86box/video.h>

#define DEVICE_LIST_FORMAT 1

/* The buses of cards and machines have the same bits. */
static const struct {
    uint32_t    flag;
    const char *name;
} buses[] = {
    { DEVICE_CASETTE, "cassette" },
    { DEVICE_SIDECAR, "sidecar"  },
    { DEVICE_ISA,     "isa"      },
    { DEVICE_XT_KBC,  "xt_kbc"   },
    { DEVICE_CBUS,    "cbus"     },
    { DEVICE_ISA16,   "isa16"    },
    { DEVICE_AT_KBC,  "at_kbc"   },
    { DEVICE_MCA,     "mca"      },
    { DEVICE_MCA32,   "mca32"    },
    { DEVICE_PS2_KBC, "ps2"      },
    { DEVICE_PCMCIA,  "pcmcia"   },
    { DEVICE_HIL,     "hil"      },
    { DEVICE_EISA,    "eisa"     },
    { DEVICE_AT32,    "at32"     },
    { DEVICE_OLB,     "olb"      },
    { DEVICE_VLB,     "vlb"      },
    { DEVICE_PCI,     "pci"      },
    { DEVICE_CARDBUS, "cardbus"  },
    { DEVICE_USB,     "usb"      },
    { DEVICE_AGP,     "agp"      },
    { DEVICE_AC97,    "ac97"     },
};

/* What a machine can have on board. The floppy controller is left out: many
   machines that have one do not say so in MACHINE_FDC. */
static const struct {
    uint64_t    flag;
    const char *name;
} onboard[] = {
    { MACHINE_VIDEO,   "video"   },
    { MACHINE_SOUND,   "sound"   },
    { MACHINE_NIC_PRI, "net"     },
    { MACHINE_SCSI,    "scsi"    },
    { MACHINE_IDE_PRI, "ide_pri" },
    { MACHINE_IDE_SEC, "ide_sec" },
};

/* The flags of a PC Card are those of the device on it, not of its socket. */
static uint32_t
pc_card_bus(int card)
{
    return pcmcia_card_is_cardbus(card) ? DEVICE_CARDBUS : DEVICE_PCMCIA;
}

/* The cards that the sockets of a PC Card controller take. */
static uint32_t
pc_card_sockets(int controller)
{
    uint32_t sockets = 0;

    for (int card = 1; card < pcmcia_card_count(); card++) {
        /* The machine only matters for a controller on the board. */
        if (pcmcia_config_card_fits(card, 0, 0, controller))
            sockets |= pc_card_bus(card);
    }

    return sockets;
}

static const struct {
    const char     *name;
    const device_t *(*get)(int card);
    int             (*available)(int card);
    int             (*hidden)(int card);   /* not offered in the settings */
    uint32_t        (*bus)(int card);      /* if not in the flags of the device */
    uint32_t        (*sockets)(int card);
} card_lists[] = {
    { .name = "video",             .get = video_card_getdevice,         .available = video_card_available        },
    { .name = "sound",             .get = sound_card_getdevice,         .available = sound_card_available        },
    { .name = "net",               .get = network_card_getdevice,       .available = network_card_available      },
    { .name = "scsi",              .get = scsi_card_getdevice,          .available = scsi_card_available         },
    { .name = "hdc",               .get = hdc_get_device,               .available = hdc_available               },
    { .name = "fdc",               .get = fdc_card_getdevice,           .available = fdc_card_available          },
    { .name = "cdrom_interface",   .get = cdrom_interface_get_device,   .available = cdrom_interface_available,
      .hidden = cdrom_interface_hidden },
    { .name = "isamem",            .get = isamem_get_device             },
    { .name = "isartc",            .get = isartc_get_device             },
    { .name = "isarom",            .get = isarom_get_device             },
    { .name = "pcmcia_controller", .get = pcmcia_controller_get_device, .available = pcmcia_controller_available,
      .sockets = pc_card_sockets },
    { .name = "pcmcia_card",       .get = pcmcia_card_get_device,       .bus = pc_card_bus },
    { .name = "mouse",             .get = mouse_get_device              },
};

static void
write_string(FILE *fp, const char *s)
{
    fputc('"', fp);
    for (; *s; s++) {
        const unsigned char c = (unsigned char) *s;
        if ((c == '"') || (c == '\\'))
            fprintf(fp, "\\%c", c);
        else if (c < 0x20)
            fprintf(fp, "\\u%04x", c);
        else
            fputc(c, fp);
    }
    fputc('"', fp);
}

static void
write_buses(FILE *fp, const char *key, uint32_t flags)
{
    const char *separator = "";

    fprintf(fp, "\"%s\": [", key);
    for (size_t i = 0; i < (sizeof(buses) / sizeof(buses[0])); i++) {
        if (flags & buses[i].flag) {
            fprintf(fp, "%s\"%s\"", separator, buses[i].name);
            separator = ", ";
        }
    }
    fprintf(fp, "]");
}

/* The processors that a machine takes, by the rules of the settings. */
static void
write_machine_cpus(FILE *fp, int m)
{
    const char *separator = "";

    fprintf(fp, "\"cpus\": {");
    for (int f = 0; cpu_families[f].package; f++) {
        const cpu_family_t *family = &cpu_families[f];
        uint32_t            last   = 0;

        for (int c = 0; family->cpus[c].cpu_type; c++) {
            /* The same speed can be there with several bus speeds. */
            if (!cpu_is_eligible(family, c, m) || (family->cpus[c].rspeed == last))
                continue;
            if (!last) {
                fprintf(fp, "%s", separator);
                write_string(fp, family->internal_name);
                fprintf(fp, ": [");
                separator = ", ";
            } else
                fprintf(fp, ", ");
            last = family->cpus[c].rspeed;
            fprintf(fp, "%u", last);
        }
        if (last)
            fprintf(fp, "]");
    }
    fprintf(fp, "}");
}

static void
write_machines(FILE *fp)
{
    fprintf(fp, "  \"machines\": [");
    for (int m = 0; machine_get_internal_name_ex(m) != NULL; m++) {
        const machine_t *board     = &machines[m];
        const char      *separator = "";
        uint32_t         slots     = (uint32_t) board->bus_flags;

        /* A bus without slots, see device_is_valid(). */
        if (board->flags & MACHINE_PCI_INTERNAL)
            slots &= ~DEVICE_PCI;
        if (board->flags & MACHINE_AGP_INTERNAL)
            slots &= ~DEVICE_AGP;

        fprintf(fp, "%s\n    { \"id\": ", m ? "," : "");
        write_string(fp, board->internal_name);
        fprintf(fp, ", \"name\": ");
        write_string(fp, board->name);
        fprintf(fp, ", \"available\": %s, ", machine_available(m) ? "true" : "false");
        write_buses(fp, "bus", slots);
        fprintf(fp, ", \"onboard\": [");
        for (size_t i = 0; i < (sizeof(onboard) / sizeof(onboard[0])); i++) {
            if (board->flags & onboard[i].flag) {
                fprintf(fp, "%s\"%s\"", separator, onboard[i].name);
                separator = ", ";
            }
        }
        fprintf(fp, "], \"video_fixed\": %s", (board->flags & MACHINE_VIDEO_ONLY) ? "true" : "false");
        fprintf(fp, ", \"memory_kb\": { \"min\": %u, \"max\": %u, \"step\": %i }, ",
                (uint32_t) board->ram.min, (uint32_t) board->ram.max, (int) board->ram.step);
        write_machine_cpus(fp, m);
        fprintf(fp, " }");
    }
    fprintf(fp, "\n  ],\n");
}

static void
write_cpus(FILE *fp)
{
    fprintf(fp, "  \"cpus\": [");
    for (int f = 0; cpu_families[f].package; f++) {
        fprintf(fp, "%s\n    { \"id\": ", f ? "," : "");
        write_string(fp, cpu_families[f].internal_name);
        fprintf(fp, ", \"manufacturer\": ");
        write_string(fp, cpu_families[f].manufacturer);
        fprintf(fp, ", \"name\": ");
        write_string(fp, cpu_families[f].name);
        fprintf(fp, " }");
    }
    fprintf(fp, "\n  ]");
}

static void
write_cards(FILE *fp, int list)
{
    const char     *separator = "";
    const device_t *dev;

    fprintf(fp, ",\n  \"%s\": [", card_lists[list].name);
    for (int c = 0; (dev = card_lists[list].get(c)) != NULL; c++) {
        /* No card, and the one on the board: not cards of their own. */
        if (!dev->internal_name || !strcmp(dev->internal_name, "none") || !strcmp(dev->internal_name, "internal"))
            continue;
        if (card_lists[list].hidden && card_lists[list].hidden(c))
            continue;
        const int available = card_lists[list].available ? card_lists[list].available(c) : device_available(dev);

        fprintf(fp, "%s\n    { \"id\": ", separator);
        write_string(fp, dev->internal_name);
        fprintf(fp, ", \"name\": ");
        write_string(fp, dev->name);
        fprintf(fp, ", \"available\": %s, ", available ? "true" : "false");
        write_buses(fp, "bus", card_lists[list].bus ? card_lists[list].bus(c) : (dev->flags & DEVICE_BUS));
        if (card_lists[list].sockets) {
            fprintf(fp, ", ");
            write_buses(fp, "sockets", card_lists[list].sockets(c));
        }
        fprintf(fp, " }");
        separator = ",";
    }
    fprintf(fp, "\n  ]");
}

int
device_list_write(const char *fn)
{
    FILE *fp = plat_fopen(fn, "wb");

    if (fp == NULL) {
        always_log("Can't write the device list to %s\n", fn);
        return 0;
    }

    fprintf(fp, "{\n  \"format\": %i,\n  \"version\": ", DEVICE_LIST_FORMAT);
    write_string(fp, EMU_VERSION_FULL);
    fprintf(fp, ",\n");
    write_machines(fp);
    write_cpus(fp);
    for (int i = 0; i < (int) (sizeof(card_lists) / sizeof(card_lists[0])); i++)
        write_cards(fp, i);
    fprintf(fp, "\n}\n");

    const int failed = ferror(fp);
    if (fclose(fp) || failed) {
        always_log("Can't write the device list to %s\n", fn);
        return 0;
    }
    return 1;
}
