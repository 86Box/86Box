/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the IBM ThinkPad 380D (2635), in development.
 *
 *          The real machine has an Intel 430MX (82437MX MTSC + 82438MX
 *          MTDP), an 82371MX MPIIX, a NeoMagic NM2093 on PCI device 3, a
 *          Cirrus Logic CL-PD6729 on PCI device 13h, a NS PC87338 Super
 *          I/O and an IBM ASIC at 15E8h-15EFh that pages the 512 KiB
 *          flash through a 128 KiB window.
 *
 *          The 82437MX MTSC is the 430FX code with the MX differences; the
 *          82371MX MPIIX is its own device, and the I/O at 15E8h-15EFh is
 *          decoded through its programmable chip select (PCSC). MPIIX SMOUT
 *          bit 3 switches ports 70h/71h to a second 128-byte CMOS bank
 *          (measured on a 380D), kept here in tp380d_cmos2.nvr.
 *
 *          Temporary approximations, to be replaced:
 *          - a generic PS/2 keyboard controller in place of IBM's;
 *          - the IBM ASIC: the flash page select (15EAh bits 1:0) and the
 *            15EEh/15EFh index 08h bit 0 the boot block tests are modelled,
 *            the other registers are stored and logged;
 *          - the second CMOS bank starts out zero, not with the laptop's
 *            (unknown) contents;
 *          - the NM2093 maps its own VBIOS at C0000, rather than the copy
 *            in the system flash at 60000.
 *
 * Authors: Dizzy O'Malley-Morrison
 *
 *          Copyright 2026 Dizzy O'Malley-Morrison.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/mem.h>
#include <86box/io.h>
#include <86box/rom.h>
#include <86box/device.h>
#include <86box/chipset.h>
#include <86box/keyboard.h>
#include <86box/flash.h>
#include <86box/timer.h>
#include <86box/nvr.h>
#include <86box/sio.h>
#include <86box/video.h>
#include "cpu.h"
#include <86box/machine.h>
#include <86box/pci.h>
#include <86box/plat_unused.h>
#include <86box/pcmcia.h>
#include <86box/sound.h>

#ifdef ENABLE_TP380D_LOG
int tp380d_do_log = ENABLE_TP380D_LOG;

static void
tp380d_log(const char *fmt, ...)
{
    va_list ap;

    if (tp380d_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define tp380d_log(fmt, ...)
#endif

#define TP380D_ASIC_BASE 0x15e8


/* The IBM ASIC behind the MPIIX PCSC decode at 15E8h-15EFh. */
typedef struct tp380d_asic_t {
    uint8_t regs[8];
    uint8_t idx[256]; /* Data behind the 15EEh index / 15EFh data pair. */
    void   *flash;
    uint16_t base; /* Where the MPIIX's PCSC decode puts it; 0 = not decoded. */
    uint16_t size;
    /* Second 128-byte CMOS bank behind ports 70h/71h while MPIIX SMOUT (0CEh)
       bit 3 is set. [M] 380D probe (private/380d-caps/cmos-smout-result.txt):
       static, no RTC bytes, 00h-6Fh sum to 00h (BIOS check, E000:4D33), content
       unknown to us. Default here is all zero [I]; it is kept in a file. */
    uint8_t alt[128];
    nvr_t  *nvr;
} tp380d_asic_t;

static void
tp380d_smout(uint8_t val, void *priv)
{
    tp380d_asic_t *dev = (tp380d_asic_t *) priv;

    if (dev->nvr != NULL)
        nvr_at_set_alt_bank(dev->nvr, (val & 0x08) ? dev->alt : NULL);
}

/*
   15EAh bits 1:0 page the flash: the 128 KiB window shows flash page
   3 - (bits 1:0), so 00 (the reset state) shows the boot block's page
   [B: BIOS F000:D086, flshbios.sys function 8; the reset state is I].
 */
static void
tp380d_asic_set_page(tp380d_asic_t *dev)
{
    const uint32_t page = 3 - (dev->regs[2] & 0x03);

    intel_flash_bios_set_page(dev->flash, page << 17);
}

static uint8_t
tp380d_asic_read(uint16_t port, void *priv)
{
    const tp380d_asic_t *dev = (tp380d_asic_t *) priv;
    uint8_t              ret = 0xff;

    /* The ASIC is the upper half of the 16-byte PCSC window the BIOS programs [B]. */
    if ((port & 0xfff8) == TP380D_ASIC_BASE)
        ret = ((port & 7) == 7) ? dev->idx[dev->regs[6]] : dev->regs[port & 7];

    tp380d_log("TP380D ASIC: read  %04X = %02X\n", port, ret);

    return ret;
}

static void
tp380d_asic_write(uint16_t port, uint8_t val, void *priv)
{
    tp380d_asic_t *dev = (tp380d_asic_t *) priv;
    const uint8_t  old = dev->regs[port & 7];

    tp380d_log("TP380D ASIC: write %04X = %02X\n", port, val);
    if ((port & 0xfff8) != TP380D_ASIC_BASE)
        return;

    if ((port & 7) == 7)
        dev->idx[dev->regs[6]] = val;
    else
        dev->regs[port & 7] = val;
    if (((port & 7) == 2) && ((old ^ val) & 0x03))
        tp380d_asic_set_page(dev);
}

static void
tp380d_asic_pcs(uint16_t base, uint16_t size, int enable, void *priv)
{
    tp380d_asic_t *dev = (tp380d_asic_t *) priv;

    if (dev->base) {
        io_removehandler(dev->base, dev->size, tp380d_asic_read, NULL, NULL, tp380d_asic_write, NULL, NULL, dev);
        dev->base = 0;
    }
    if (enable) {
        dev->base = base;
        dev->size = size;
        io_sethandler(dev->base, dev->size, tp380d_asic_read, NULL, NULL, tp380d_asic_write, NULL, NULL, dev);
    }
    tp380d_log("TP380D ASIC: decode %s, base %04X\n", dev->base ? "on" : "off", base);
}

static void
tp380d_asic_reset(void *priv)
{
    tp380d_asic_t *dev = (tp380d_asic_t *) priv;

    memset(dev->regs, 0x00, sizeof(dev->regs));
    memset(dev->idx, 0x00, sizeof(dev->idx));
    /*
       Index 08h bit 0: the boot block (F000:E500, called at E1B7) tests it. Clear,
       it jumps to a serial-console ROM monitor on COM1 (0:CB86 after a copy to
       RAM); set, it runs the normal POST [B]. That the laptop's value is 01h at
       power-on follows from its booting normally; the other bits are unknown [I].
     */
    dev->idx[0x08] = 0x01;
    tp380d_asic_set_page(dev);
}

static void *
tp380d_asic_init(UNUSED(const device_t *info))
{
    tp380d_asic_t *dev = (tp380d_asic_t *) calloc(1, sizeof(tp380d_asic_t));

    dev->flash = device_add(&intel_flash_bxt_paged_device);
    tp380d_asic_reset(dev);

    dev->nvr = device_get_priv(&nvr_at_device);
    {
        char  fn[] = "tp380d_cmos2.nvr";
        char  md[] = "rb";
        FILE *fp   = nvr_fopen(fn, md);

        if (fp != NULL) {
            if (fread(dev->alt, 1, sizeof(dev->alt), fp) != sizeof(dev->alt))
                memset(dev->alt, 0x00, sizeof(dev->alt));
            fclose(fp);
        }
    }

    return dev;
}

static void
tp380d_asic_close(void *priv)
{
    tp380d_asic_t *dev = (tp380d_asic_t *) priv;
    char           fn[] = "tp380d_cmos2.nvr";
    char           md[] = "wb";
    FILE          *fp   = nvr_fopen(fn, md);

    if (fp != NULL) {
        fwrite(dev->alt, 1, sizeof(dev->alt), fp);
        fclose(fp);
    }
    free(priv);
}

static const device_t tp380d_asic_device = {
    .name          = "IBM ThinkPad 380D ASIC",
    .internal_name = "tp380d_asic",
    .flags         = 0,
    .local         = 0,
    .init          = tp380d_asic_init,
    .close         = tp380d_asic_close,
    .reset         = tp380d_asic_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

int
machine_at_tp380d_init(const machine_t *model)
{
    int   ret;
    void *mpiix;
    void *asic;

    /* The whole 512 KiB flash; file offset = flash offset [B]. */
    ret = bios_load_linear("roms/machines/tp380d/i1et49ww.bin",
                           0x00080000, 524288, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    tp380d_log("TP380D: in development; a generic KBC stands in "
               "for the IBM keyboard controller\n");

    /* The two devices behind the bridge take the normal slots in this order:
       the NM2093 at 03h, then the PD6729 at 13h [M: pci.txt]. */
    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x01, PCI_CARD_SOUTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x03, PCI_CARD_NORMAL,      1, 0, 0, 0);
    pci_register_slot(0x13, PCI_CARD_NORMAL,      2, 0, 0, 0);

    if (gfxcard[0] == VID_INTERNAL)
        device_add(machine_get_vid_device(machine));
    /* The onboard Crystal CS4236 [PSREF]; the BIOS configures it through SLAM at POST [B]. */
    if (sound_card_current[0] == SOUND_INTERNAL)
        device_add(machine_get_snd_device(machine));
    /* Here, not in pcmcia_reset(), so that it takes slot 13h whatever else is fitted. */
    if (pcmcia_enabled && pcmcia_controller_is_internal(pcmcia_controller_type))
        device_add(machine_get_pcmcia_device(machine));

    device_add_params(machine_get_kbc_device(machine), (void *) model->kbc_params);
    device_add(&i430mx_device);
    mpiix = device_add(&mpiix_device);
    device_add_params(&pc873xx_device, (void *) (PC87338 | PCX730X_02E));
    asic = device_add(&tp380d_asic_device);
    mpiix_set_pcs_handler(mpiix, tp380d_asic_pcs, asic);
    mpiix_set_smout_handler(mpiix, tp380d_smout, asic);

    return ret;
}
