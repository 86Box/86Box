/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Common code to handle all sorts of disk controllers.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2016-2018 Miran Grca.
 *          Copyright 2017-2018 Fred N. van Kempen.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/lpt.h>
#include <86box/hdd.h>
#include <86box/hdc.h>
#include <86box/hdc_ide.h>
#include <86box/pc98_sasi.h>
#include <86box/virtio.h>

int hdc_current[HDC_MAX] = { 0, 0 };

int hdc_onboard_enabled  = 1;

#ifdef ENABLE_HDC_LOG
int hdc_do_log = ENABLE_HDC_LOG;

static void
hdc_log(const char *fmt, ...)
{
    va_list ap;

    if (hdc_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define hdc_log(fmt, ...)
#endif

/* Each controller, with the bus of the drives it takes where that is not
   IDE: IDE boards are claimed through device_t.ide_boards instead. */
static const struct {
    const device_t *device;
    int             bus;
} controllers[] = {
    // clang-format off
    { &device_none                          },
    { &device_internal                      },
    /* ISA */
    { &xtide_acculogic_device               },
    { &st506_xt_dtc5150x_device,          HDD_BUS_MFM  },
    { &st506_xt_xebec_device,             HDD_BUS_MFM  },
    { &xtide_device                         },
    { &xtide_rev2_device                    },
    { &jride_device                         },
    { &st506_xt_st11_m_device,            HDD_BUS_MFM  },
    { &st506_xt_st11_r_device,            HDD_BUS_MFM  },
    { &xta_st50x_device,                  HDD_BUS_XTA  },
    { &st506_xt_victor_v86p_device,       HDD_BUS_MFM  },
    { &st506_xt_wd1002a_27x_device,       HDD_BUS_MFM  },
    { &st506_xt_wd1002a_wx1_device,       HDD_BUS_MFM  },
    { &st506_xt_wd1004_27x_device,        HDD_BUS_MFM  },
    { &st506_xt_wd1004a_27x_device,       HDD_BUS_MFM  },
    { &st506_xt_wd1004a_wx1_device,       HDD_BUS_MFM  },
    { &xta_wdxt150_device,                HDD_BUS_XTA  },
    { &st506_xt_wdxt_gen_device,          HDD_BUS_MFM  },
    /* ISA16 */
    { &ide_isa_device                       },
    { &ide_isa_2ch_device                   },
    { &xtide_at_device                      },
    { &xtide_at_2ch_device                  },
    { &xtide_at_ps2_device                  },
    { &xtide_at_ps2_2ch_device              },
    { &ide_ter_device                       },
    { &ide_qua_device                       },
    { &st506_at_wd1003_device,            HDD_BUS_MFM  },
    { &esdi_at_wd1007vse1_device,         HDD_BUS_ESDI },
#ifdef USE_PC9801_27
    /* C-BUS */
    { &pc98_sasi_device,                  HDD_BUS_SASI },
#endif
    /* MCA */
    { &esdi_ps2_device,                   HDD_BUS_ESDI },
    { &st506_ps2_device,                  HDD_BUS_MFM  },  
    { &mcide_device                         },
    /* VLB */
#if 0
    { &ide_ali5213_device                   }, /* TODO: to add standalone ADI2 HDC */
#endif
    { &ide_cmd640_vlb_device                },
    { &ide_vlb_device                       },
    { &ide_vlb_2ch_device                   },
    { &ide_opti611_vlb_device               },
    { &ide_qd6500_vlb_device                },
    { &ide_w83769f_vlb_device               }, /* TODO: to add implement W83759 IDE controller */
    /* PCI */
    { &ide_cmd640_pci_device                },
    { &ide_cmd646_ter_qua_device            },
    { &ide_cmd648_ter_qua_device            },
    { &ide_cmd649_ter_qua_device            },
    { &ide_pci_device                       },
    { &ide_pci_2ch_device                   },
    { &pdc20269_device                      },
    { &pdc20262_device                      },
    { &ide_w83769f_pci_device               }, /* PCI variant? TODO: to add implement W83759 IDE controller */
    { &virtio_blk_adapter_device,        HDD_BUS_VIRTIO },
    { NULL                                  }
    // clang-format on
};

/* Initialize the 'hdc_current' value based on configured HDC name. */
void
hdc_init(void)
{
    hdc_log("HDC: initializing..\n");

    /* Zero all the hard disk image arrays. */
    hdd_image_init();
}

/* Reset the HDC, whichever one that is. */
void
hdc_reset(void)
{
    hdc_onboard_enabled = 1;

    for (int i = 0; i < HDC_MAX; i++) {
        hdc_log("HDC %i: reset(current=%d, internal=%d)\n", i,
                hdc_current[i], hdc_current[i] == HDC_INTERNAL);

        /* Install controllers selected in settings. A SASI disk entry alone
           leaves the PC-9801-27 slot empty. */
        if (hdc_current[i] > HDC_INTERNAL)
            device_add_inst(controllers[hdc_current[i]].device, i + 1);
    }

    /* A hard disk on a parallel port is reached through a bridge, which is
       not something the user picks: putting the disk on the port is the
       whole configuration. The bridge claims the port with lpt_attach(),
       first claim wins. */
    for (int port = 0; port < PARALLEL_MAX; port++) {
        for (int c = 0; c < HDD_NUM; c++) {
            if (hdd_is_valid(c) && (hdd[c].bus_type == HDD_BUS_LPT) && (hdd[c].channel == port)) {
                device_add_inst(hdd_lpt_bridge_device(hdd[c].lpt_bridge),
                                port + 1);
                break;
            }
        }
    }
}

const char *
hdc_get_internal_name(int hdc)
{
    return device_get_internal_name(controllers[hdc].device);
}

int
hdc_get_from_internal_name(const char *s)
{
    int c = 0;

    while (controllers[c].device != NULL) {
        if (!strcmp(controllers[c].device->internal_name, s))
            return c;
        c++;
    }

    return 0;
}

const device_t *
hdc_get_device(int hdc)
{
    if (hdc == HDC_INTERNAL) {
        const device_t *dev = machine_get_hdc_device(machine);

        if (dev != NULL)
            return dev;
    }

    return (controllers[hdc].device);
}

int
hdc_has_config(int hdc)
{
    const device_t *dev = hdc_get_device(hdc);

    if (dev == NULL)
        return 0;

    if (!device_has_config(dev))
        return 0;

    return 1;
}

int
hdc_get_flags(int hdc)
{
    return (controllers[hdc].device->flags);
}

/* Who has the drives of an MFM/RLL, XTA, ESDI or SASI bus, for a machine and
   the disk controllers selected: the machine's own controller, with the
   Internal one selected, or else the first card that takes that bus.
   Returns 0 when nothing does. */
int
hdc_plan(bus_owner_t *owner, int bus, int mach, const int hdc[])
{
    const machine_t *m    = &machines[mach];
    uint64_t         flag = 0;

    memset(owner, 0, sizeof(bus_owner_t));

    switch (bus) {
        case HDD_BUS_MFM:
            flag = MACHINE_MFM;
            break;
        case HDD_BUS_XTA:
            flag = MACHINE_XTA;
            break;
        case HDD_BUS_ESDI:
            flag = MACHINE_ESDI;
            break;
        case HDD_BUS_SASI:
            if (!IS_ARCH(mach, MACHINE_PC98) && !machine_has_flags_64(mach, MACHINE_SASI))
                return 0;
            flag = MACHINE_SASI;
            break;
        case HDD_BUS_VIRTIO:
            /* No machine brings one on its board, so the only way to have
               one is the card, and the flag stays clear. */
            break;
        default:
            return 0;
    }

    if ((m->flags & flag) && (hdc[0] == HDC_INTERNAL)) {
        owner->onboard = 1;
        return 1;
    }

    for (int i = 0; i < HDC_MAX; i++) {
        if ((hdc[i] > HDC_INTERNAL) && (controllers[hdc[i]].bus == bus)) {
            owner->device   = controllers[hdc[i]].device;
            owner->instance = i + 1;
            return 1;
        }
    }

    return 0;
}

int
hdc_available(int hdc)
{
    return (device_available(controllers[hdc].device));
}
