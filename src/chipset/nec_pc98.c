/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NEC PC-98 system board memory decoding: the banked IPL and flash
 *          ROMs, the BIOS shadow RAM and the memory windows.
 *
 *          The VX exposes a 96 KiB CPU window into a 192 KiB IPL region:
 *          bank 0 contains the ITF reset firmware, bank 1 the main BIOS.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/chipset.h>
#include <86box/io.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/nec_pc98.h>
#include <86box/pc98_bios_patch.h>
#include <86box/pc98_log.h>
#include <86box/pc98_rom.h>
#include <86box/rom.h>
#include <86box/sound.h>
#include <86box/ui.h>
#include <86box/vid_pc98.h>

struct nec_pc98_t {
    pc98_model_t   model;
    void          *video; /* set by nec_pc98_attach_video() */

    uint8_t       *ipl;
    uint8_t       *firmware_banks;
    rom_t          sound_bios;
    const uint8_t *ide_bios;
    uint8_t        ipl_bank;
    uint8_t        flash_bank;
    mem_mapping_t  ipl_low_map;
    mem_mapping_t  ipl_high_map;
    mem_mapping_t  ipl_reset_map;
    mem_mapping_t  ide_bios_map;

    /* BX4 063Ch flash window at D8000h: the IDE BIOS (bank 3), the PCI
     * BIOS or the ACFG ROM (bank 0); see flash_window_out(). */
    uint8_t        flash_window;
    mem_mapping_t  pci_bios_map;

    /* BX4 BIOS shadow: the RAM hidden under C0000h-FFFFFh, reached through
     * the 80000h-9FFFFh window (0461h) and shown at E8000h-FFFFFh by 053Dh. */
    uint8_t       *shadow_ram;
    uint8_t        window_bank;
    uint8_t        window_a_bank; /* 0463h: A0000h-BFFFFh RAM window bank */
    uint8_t        ram_bios_ctrl;
    mem_mapping_t  window_map;
};

/*
 * BX4 BIOS shadow RAM.  There is no NEC documentation; this is what the ITF
 * (logical bank 4) does with it:
 *
 *   F800:01D3  0461h <- 0Eh, then copies F800:0 (32 KiB) to 9800:0 and
 *              E800:0 (64 KiB) to 8800:0: the 80000h-9FFFFh window now
 *              reaches E0000h-FFFFFh, so this fills the RAM under the BIOS.
 *   F800:0201  0461h <- 0Ch: the window reaches C0000h-DFFFFh (the IDE BIOS
 *              is copied to D8000h when F0h reports an IDE drive).
 *   F800:025B  053Dh <- 02h and the ITF checksums E800/F800 again: from now
 *              on E8000h-FFFFFh read the RAM copy.  0461h <- 08h (F800:0265)
 *              puts the window back on 80000h.
 *   F800:19DA  0461h <- 0Eh, and the ITF patches the copy: 98E8:0010 is the
 *              IDE drive mask the IDE BIOS later reads at F8E8:0010.
 *
 * So 0461h selects the window bank as (value & FEh) << 16, with 08h the
 * identity mapping, and 053Dh bit 1 shows the RAM at E8000h-FFFFFh in place of
 * the BIOS ROM whenever 043Dh selects the normal BIOS.  The other 053Dh bits
 * (2, 4, 6) are stored but not modelled.  The RAM is kept apart from the
 * 384 KiB hole backing that 86Box remaps to the top of memory.
 */
#define PC98_SHADOW_BASE       0x000c0000u
#define PC98_SHADOW_SIZE       0x00040000u
#define PC98_SHADOW_IPL_OFFSET (0x000e8000u - PC98_SHADOW_BASE)
#define PC98_WINDOW_BASE       0x00080000u
#define PC98_WINDOW_SIZE       0x00020000u
#define PC98_WINDOW_IDENTITY   0x08u
#define PC98_RAM_BIOS_E8000    0x02u
#define PC98_RAM_BIOS_D8000    0x10u

static uint32_t
pc98_window_target(const nec_pc98_t *d, uint32_t addr)
{
    return ((uint32_t) (d->window_bank & 0xfeu) << 16) + (addr & (PC98_WINDOW_SIZE - 1u));
}

static uint8_t
window_rb(uint32_t addr, void *priv)
{
    const nec_pc98_t *d      = (const nec_pc98_t *) priv;
    const uint32_t      target = pc98_window_target(d, addr);

    if ((target >= PC98_SHADOW_BASE) && (target < PC98_SHADOW_BASE + PC98_SHADOW_SIZE))
        return d->shadow_ram[target - PC98_SHADOW_BASE];
    return mem_readb_phys(target);
}

static uint16_t
window_rw(uint32_t addr, void *priv)
{
    return (uint16_t) (window_rb(addr, priv) | ((uint16_t) window_rb(addr + 1u, priv) << 8));
}

static uint32_t
window_rl(uint32_t addr, void *priv)
{
    return (uint32_t) window_rw(addr, priv) | ((uint32_t) window_rw(addr + 2u, priv) << 16);
}

static void
window_wb(uint32_t addr, uint8_t val, void *priv)
{
    nec_pc98_t  *d      = (nec_pc98_t *) priv;
    const uint32_t target = pc98_window_target(d, addr);

    if ((target >= PC98_SHADOW_BASE) && (target < PC98_SHADOW_BASE + PC98_SHADOW_SIZE))
        d->shadow_ram[target - PC98_SHADOW_BASE] = val;
    else
        mem_writeb_phys(target, val);
}

static void
window_ww(uint32_t addr, uint16_t val, void *priv)
{
    window_wb(addr, (uint8_t) val, priv);
    window_wb(addr + 1u, (uint8_t) (val >> 8), priv);
}

static void
window_wl(uint32_t addr, uint32_t val, void *priv)
{
    window_ww(addr, (uint16_t) val, priv);
    window_ww(addr + 2u, (uint16_t) (val >> 16), priv);
}

static void
window_bank_out(uint16_t port, uint8_t val, void *priv)
{
    nec_pc98_t *d = (nec_pc98_t *) priv;
    (void) port;

    d->window_bank = val;
    if ((val & 0xfeu) == PC98_WINDOW_IDENTITY)
        mem_mapping_disable(&d->window_map);
    else
        mem_mapping_enable(&d->window_map);
    flushmmucache();
}

static uint8_t
window_bank_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const nec_pc98_t *) priv)->window_bank;
}

static void
ram_bios_out(uint16_t port, uint8_t val, void *priv)
{
    nec_pc98_t *d = (nec_pc98_t *) priv;
    (void) port;

    /* On the An, the ITF sets bit 4 to copy the IDE BIOS (F800:1D71)
     * and again for the option ROM scan (F800:332A). Approximate the
     * D8000h window with the ROM itself until shadow RAM is modelled. */
    if ((d->model == PC98_MODEL_AP2) && ((val ^ d->ram_bios_ctrl) & PC98_RAM_BIOS_D8000)) {
        if (val & PC98_RAM_BIOS_D8000)
            mem_mapping_enable(&d->ide_bios_map);
        else
            mem_mapping_disable(&d->ide_bios_map);
    }
    d->ram_bios_ctrl = val;
    flushmmucache();
}

static uint8_t
ram_bios_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const nec_pc98_t *) priv)->ram_bios_ctrl;
}

static void
window_a_bank_out(uint16_t port, uint8_t val, void *priv)
{
    nec_pc98_t *d = (nec_pc98_t *) priv;
    (void) port;

    d->window_a_bank = val & 0xfeu;
    flushmmucache();
}

static uint8_t
window_a_bank_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const nec_pc98_t *) priv)->window_a_bank;
}

static uint8_t
ipl_rb(uint32_t addr, void *priv)
{
    nec_pc98_t *d   = (nec_pc98_t *) priv;
    uint32_t      off = pc98_ipl_window_offset(addr);
    if (!d->ipl || off >= PC98_IPL_WINDOW_SIZE)
        return 0xff;
    if (d->firmware_banks && d->flash_bank < 8 && off >= 0x10000u)
        return d->firmware_banks[d->flash_bank * PC98_BX4_BANK_SIZE + off - 0x10000u];
    if (d->shadow_ram && d->ipl_bank && (d->ram_bios_ctrl & PC98_RAM_BIOS_E8000))
        return d->shadow_ram[PC98_SHADOW_IPL_OFFSET + off];
    return d->ipl[(uint32_t) d->ipl_bank * PC98_IPL_WINDOW_SIZE + off];
}

static uint16_t
ipl_rw(uint32_t addr, void *priv)
{
    return (uint16_t) (ipl_rb(addr, priv) | ((uint16_t) ipl_rb(addr + 1u, priv) << 8));
}

static uint32_t
ipl_rl(uint32_t addr, void *priv)
{
    return (uint32_t) ipl_rw(addr, priv) | ((uint32_t) ipl_rw(addr + 2u, priv) << 16);
}

/* The onboard IDE interface's BIOS (hdc_ide_pc98.c maps none of its own):
 * 8 KiB of the machine's flash at D8000h. On the Ap2 it is the first 8 KiB of
 * logical bank 3, an expansion-ROM image with 55h AAh at offset 9 that sums to
 * 00h; its own code puts it at segment D800h in normal mode (bank 3 offset
 * 0C79h). Not modelled: the hi-res placement at E6000h/E8000h (port 063Dh
 * bit 1). Other models map nothing until their copy has been located. */
#define PC98_IDE_BIOS_BASE 0x000d8000u
#define PC98_IDE_BIOS_SIZE 0x2000u

static const uint8_t *
pc98_ide_bios_find(const nec_pc98_t *d)
{
    const uint8_t *bios;
    uint8_t        sum = 0;

    /* The BX4's bank 3 is the same kind of image (55h AAh at offset 9,
     * 8 KiB summing to 00h). */
    if (!d->firmware_banks ||
        ((d->model != PC98_MODEL_AP2) && (d->model != PC98_MODEL_BX4)))
        return NULL;

    bios = d->firmware_banks + 3u * PC98_BX4_BANK_SIZE;
    for (uint32_t i = 0; i < PC98_IDE_BIOS_SIZE; i++)
        sum += bios[i];
    if ((bios[9] != 0x55u) || (bios[10] != 0xaau) || (sum != 0u))
        return NULL;

    return bios;
}

static uint8_t
ide_bios_rb(uint32_t addr, void *priv)
{
    const nec_pc98_t *d = (const nec_pc98_t *) priv;
    return d->ide_bios[addr & (PC98_IDE_BIOS_SIZE - 1u)];
}

static uint16_t
ide_bios_rw(uint32_t addr, void *priv)
{
    return (uint16_t) (ide_bios_rb(addr, priv) | ((uint16_t) ide_bios_rb(addr + 1u, priv) << 8));
}

static uint32_t
ide_bios_rl(uint32_t addr, void *priv)
{
    return (uint32_t) ide_bios_rw(addr, priv) | ((uint32_t) ide_bios_rw(addr + 2u, priv) << 16);
}

static void
pc98_install_ide_bios(nec_pc98_t *d)
{
    d->ide_bios = pc98_ide_bios_find(d);
    if (!d->ide_bios)
        return;

    mem_mapping_add(&d->ide_bios_map, PC98_IDE_BIOS_BASE, PC98_IDE_BIOS_SIZE,
                    ide_bios_rb, ide_bios_rw, ide_bios_rl, NULL, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, d);

    if ((d->model == PC98_MODEL_AP2) && (pc98_board_variant == PC98_VARIANT_AN)) {
        mem_mapping_disable(&d->ide_bios_map);
        io_sethandler(0x053d, 1, ram_bios_in, NULL, NULL, ram_bios_out, NULL, NULL, d);
    }
}

/*
 * BX4 flash window select, port 063Ch.  The BX4 shows one 16 KiB half of a
 * flash bank at D8000h-DBFFFh: bit 0 picks logical bank 0 (1) or the IDE
 * BIOS in bank 3 (0), and with bank 0 bit 1 picks its upper half.  There is
 * no NEC documentation; this is what the firmware does with it:
 *
 *   - The system BIOS's PCI BIOS gates (bank 6 offsets 56C3h and 56D2h, the
 *     targets of the F000:560Ch/560Fh jump table) read 063Ch, clear bit 1,
 *     set bit 0 and far-jump to D800:0018h (AH=CCh) or D800:001Bh (AH=B1h),
 *     the bank-0 PCI BIOS dispatchers, restoring 063Ch on the way out.  The
 *     BIOS32 service directory (_32_ at bank 6 offset 4C40h) enters through
 *     the same gates.
 *   - The ACFG gate (bank 6 offset 5672h, F560:0018h) sets bit 0, copies
 *     BL bit 0 to bit 1 and far-calls the pointer at 0000:04ACh.
 *     F560:0015h enters it with BL = 1 and D800:000Ch (so 03h); POST does
 *     this once, from FD80:2690h, before the option-ROM scan.  The
 *     upper half of bank 0 is NEC's ACFG (C-bus plug and play) ROM: its
 *     000Ch entry copies 16 KiB from D800:0000h to 4000:0000h, i.e. itself,
 *     runs the copy, then switches to 01h for 3 KiB of the PCI BIOS
 *     (bank 0 offsets 4133h-418Dh) and back to 03h.  Its 0018h entry is a
 *     PnP-BIOS style dispatcher (function 40h, else 82h), which the IDE BIOS
 *     and the bank-0 halves reach through the shared gate at offset 003Ah
 *     that sets 03h and jumps to D800:0018h.
 *   - The BIOS's IDE BIOS data reader (bank 6 offset 6000h) writes 00h and
 *     reads IDE BIOS tables at D9C0h.  With no IDE device the ITF leaves 01h
 *     (bank 4 offset 0231h), which hides the IDE BIOS from the option-ROM
 *     scan.
 *
 * So 01h shows the PCI BIOS, 03h the ACFG ROM, and 00h/02h the IDE BIOS.
 * Neither bank-0 half is an option ROM at D8000h (the ACFG ROM's 55AAh sits
 * at offset 4009h, i.e. at its offset 0009h only while 03h is selected,
 * which the scan never sees).  The IDE BIOS work RAM at DA000h-DBFFFh stays
 * in front of the window while its 1E8Eh gate is open; the real-mode PCI
 * BIOS functions (bank 0 offsets 065Eh and 02EFh-03BCh) are below DA000h.
 */
#define PC98_FLASH_WINDOW_BASE 0x000d8000u
#define PC98_FLASH_WINDOW_SIZE 0x00004000u
#define PC98_FLASH_WINDOW_INIT 0xfeu

static uint8_t
pci_bios_rb(uint32_t addr, void *priv)
{
    const nec_pc98_t *d = (const nec_pc98_t *) priv;
    /* 063Ch bit 1: the upper half of bank 0 (the ACFG ROM). */
    const uint32_t      half = (d->flash_window & 0x02u) ? PC98_FLASH_WINDOW_SIZE : 0u;
    return d->firmware_banks[half + (addr & (PC98_FLASH_WINDOW_SIZE - 1u))];
}

static uint16_t
pci_bios_rw(uint32_t addr, void *priv)
{
    return (uint16_t) (pci_bios_rb(addr, priv) | ((uint16_t) pci_bios_rb(addr + 1u, priv) << 8));
}

static uint32_t
pci_bios_rl(uint32_t addr, void *priv)
{
    return (uint32_t) pci_bios_rw(addr, priv) | ((uint32_t) pci_bios_rw(addr + 2u, priv) << 16);
}

static void
flash_window_update(nec_pc98_t *d)
{
    /* Bit 0: bank 0 (PCI BIOS or ACFG ROM) instead of the IDE BIOS. */
    if (d->flash_window & 0x01u)
        mem_mapping_enable(&d->pci_bios_map);
    else
        mem_mapping_disable(&d->pci_bios_map);
    flushmmucache();
}

static void
flash_window_out(uint16_t port, uint8_t val, void *priv)
{
    nec_pc98_t *d = (nec_pc98_t *) priv;
    (void) port;

    d->flash_window = val;
    flash_window_update(d);
}

static uint8_t
flash_window_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const nec_pc98_t *) priv)->flash_window;
}

static void
ipl_bank_out(uint16_t port, uint8_t val, void *priv)
{
    nec_pc98_t *d = (nec_pc98_t *) priv;
    (void) port;
    if (((val & 0xf0u) == 0x00u || (val & 0xf0u) == 0x10u) && ((val & 0xedu) == 0x00u)) {
        uint8_t bank = (val >> 1) & 1u;
#if PC98_LOG_ENABLED
        if (bank != d->ipl_bank)
            pc98_log("[PC98] IPL bank %u -> %u (43D=%02X)\n", d->ipl_bank, bank, val);
#endif
        d->ipl_bank   = bank;
        d->flash_bank = 0xffu;
    }
}

static void
pc98_flash_bank_out(uint16_t port, uint8_t val, void *priv)
{
    nec_pc98_t *d = priv;
    (void) port;
    /* getitf98's documented E0,E2,...EE logical bank selection at F8000h. */
    if ((val & 0xf1u) == 0xe0u)
        d->flash_bank = (val >> 1) & 7u;
    else if ((val & 0xf0u) == 0x20u)
        pc9801_video_set_ems(d->video, !!(val & 0x02u));
}

/* SETUP's onboard sound choice on the Ap2 and An, kept in the CG backup RAM.
 * Call this whenever the firmware may have finished changing it. */
void
nec_pc98_update_sound_switch(nec_pc98_t *d)
{
    if (!d || !d->video || (d->model != PC98_MODEL_AP2))
        return;

    /* SETUP stores inverted sound bits at CG 5620h, line 4 (RAM 409h):
     * 0 = disabled, 2 = sound without BIOS, 3 = sound with BIOS.
     * The firmware treats the remaining encoding, 1, as 3. */
    const uint8_t sound = (uint8_t) ~pc9801_video_get_core(d->video)->backup_ram[0x409u] & 3u;
    pc98_86_set_internal_enabled(sound != 0);
    if (d->sound_bios.rom) {
        if (sound & 1u)
            mem_mapping_enable(&d->sound_bios.mapping);
        else
            mem_mapping_disable(&d->sound_bios.mapping);
    }
}

/* The video device holds the battery-backed CG RAM with the firmware's
 * settings and the EMS window that 043Fh selects.  It is added after this
 * device, so the machine connects the two once both exist, before it adds the
 * motherboard. */
void
nec_pc98_attach_video(nec_pc98_t *d, void *video)
{
    d->video = video;
    nec_pc98_update_sound_switch(d);
}

void *
nec_pc98_get_video(const nec_pc98_t *d)
{
    return d->video;
}

static void
nec_pc98_reset(void *priv)
{
    nec_pc98_t *d = (nec_pc98_t *) priv;

    nec_pc98_update_sound_switch(d);
    d->ipl_bank   = 0;
    d->flash_bank = 0xffu;
    if ((d->model == PC98_MODEL_BX4) && d->firmware_banks) {
        d->flash_window = PC98_FLASH_WINDOW_INIT;
        flash_window_update(d);
    }
    if ((d->model == PC98_MODEL_AP2) && (d->ram_bios_ctrl & PC98_RAM_BIOS_D8000))
        mem_mapping_disable(&d->ide_bios_map);
    d->ram_bios_ctrl = 0;
    if (d->shadow_ram) {
        /* Power-on: the ITF runs from ROM and fills the RAM copy itself. */
        d->window_bank = PC98_WINDOW_IDENTITY;
        mem_mapping_disable(&d->window_map);
    }
    d->window_a_bank = 0x0au;
}

static void
nec_pc98_close(void *priv)
{
    nec_pc98_t *d = (nec_pc98_t *) priv;

    free(d->sound_bios.rom);
    free(d->ipl);
    free(d->firmware_banks);
    free(d->shadow_ram);
    free(d);
}

static void *
nec_pc98_init(const device_t *info)
{
    nec_pc98_t *d = (nec_pc98_t *) calloc(1, sizeof(*d));
    if (!d)
        return NULL;

    d->model = (pc98_model_t) info->local;
    d->ipl   = pc98_ipl_load_for_model(d->model, &d->firmware_banks);
    if (!d->ipl) {
        free(d);
        return NULL;
    }
    if ((d->model == PC98_MODEL_DA) && machine_get_config_int("skip_timer_checks") &&
        (pc98_bios_patch_da_timer(d->ipl + 0x10000u, 0x8000u) == PC98_BIOS_PATCH_UNSUPPORTED)) {
        ui_msgbox_header(MBX_ERROR, "PC-9801DA BIOS timer patch",
                         "The loaded DA BIOS revision is not supported by the timer patch. "
                         "Disable Skip BIOS timer checks to start with the original firmware.");
        free(d->ipl);
        free(d);
        return NULL;
    }

    d->ipl_bank   = 0; /* hardware reset enters the ITF bank */
    d->flash_bank = 0xffu;
#if PC98_LOG_ENABLED
    pc98_log("[PC98] IPL reset vector bytes:");
    for (unsigned i = 0; i < 16; i++)
        pc98_log(" %02X", d->ipl[0x17ff0u + i]);
    pc98_log("\n");
#endif

    /* VX presents a 0x18000 banked IPL window at E8000-FFFFF and mirrors the
     * same window at FE8000-FFFFFF for the 80286 reset vector. */
    mem_mapping_add(&d->ipl_low_map, 0x000e8000, PC98_IPL_WINDOW_SIZE,
                    ipl_rb, ipl_rw, ipl_rl, NULL, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, d);
    mem_mapping_add(&d->ipl_high_map, 0x00fe8000, PC98_IPL_WINDOW_SIZE,
                    ipl_rb, ipl_rw, ipl_rl, NULL, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, d);
    /* 32-bit upgrades fetch the reset vector at FFFFFFF0h. */
    if (PC98_MODEL_IS_486(d->model) || (is386 && !cpu_16bitbus))
        mem_mapping_add(&d->ipl_reset_map, 0xfffe8000u, PC98_IPL_WINDOW_SIZE,
                        ipl_rb, ipl_rw, ipl_rl, NULL, NULL, NULL,
                        NULL, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, d);

    if (d->model == PC98_MODEL_BX4) {
        d->shadow_ram = (uint8_t *) calloc(1, PC98_SHADOW_SIZE);
        if (d->shadow_ram) {
            d->window_bank = PC98_WINDOW_IDENTITY;
            mem_mapping_add(&d->window_map, PC98_WINDOW_BASE, PC98_WINDOW_SIZE,
                            window_rb, window_rw, window_rl,
                            window_wb, window_ww, window_wl,
                            NULL, MEM_MAPPING_INTERNAL, d); /* overrides conventional RAM */
            mem_mapping_disable(&d->window_map);
            io_sethandler(0x0461, 1, window_bank_in, NULL, NULL, window_bank_out, NULL, NULL, d);
            io_sethandler(0x053d, 1, ram_bios_in, NULL, NULL, ram_bios_out, NULL, NULL, d);
        }
    }
    d->window_a_bank = 0x0au;
    io_sethandler(0x0463, 1, (d->model == PC98_MODEL_BX4) ? window_a_bank_in : NULL, NULL, NULL,
                  window_a_bank_out, NULL, NULL, d);

    pc98_install_ide_bios(d);

    if ((d->model == PC98_MODEL_BX4) && d->firmware_banks) {
        /* Added before the onboard IDE device (machine init order), so the
         * IDE BIOS work RAM, when its gate is open, takes priority. */
        mem_mapping_add(&d->pci_bios_map, PC98_FLASH_WINDOW_BASE, PC98_FLASH_WINDOW_SIZE,
                        pci_bios_rb, pci_bios_rw, pci_bios_rl, NULL, NULL, NULL,
                        NULL, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, d);
        mem_mapping_disable(&d->pci_bios_map);
        d->flash_window = PC98_FLASH_WINDOW_INIT;
        io_sethandler(0x063c, 1, flash_window_in, NULL, NULL, flash_window_out, NULL, NULL, d);
    }

    io_sethandler(0x043d, 1, NULL, NULL, NULL, ipl_bank_out, NULL, NULL, d);
    /* The DA's 043Fh only selects its EMS window, in vid_pc98.c. */
    if (PC98_MODEL_IS_486(d->model))
        io_sethandler(0x043f, 1, NULL, NULL, NULL, pc98_flash_bank_out, NULL, NULL, d);

    if ((d->model == PC98_MODEL_AP2) && d->firmware_banks)
        rom_init_data(&d->sound_bios, d->firmware_banks + 0x0c000u,
                      0xcc000u, 0x4000, 0x3fff, MEM_MAPPING_EXTERNAL);

    return d;
}

const device_t pc9801vx_chipset_device = {
    .name          = "NEC PC-9801VX memory controller",
    .internal_name = "pc9801vx_chipset",
    .flags         = 0,
    .local         = PC98_MODEL_VX,
    .init          = nec_pc98_init,
    .close         = nec_pc98_close,
    .reset         = nec_pc98_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t pc9801da_chipset_device = {
    .name          = "NEC PC-9801DA memory controller",
    .internal_name = "pc9801da_chipset",
    .flags         = 0,
    .local         = PC98_MODEL_DA,
    .init          = nec_pc98_init,
    .close         = nec_pc98_close,
    .reset         = nec_pc98_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t pc9801bx4_chipset_device = {
    .name          = "NEC PC-9801BX4 memory controller",
    .internal_name = "pc9801bx4_chipset",
    .flags         = 0,
    .local         = PC98_MODEL_BX4,
    .init          = nec_pc98_init,
    .close         = nec_pc98_close,
    .reset         = nec_pc98_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t pc9821xe10_chipset_device = {
    .name          = "NEC PC-9821Xe10 memory controller",
    .internal_name = "pc9821xe10_chipset",
    .flags         = 0,
    .local         = PC98_MODEL_BX4,
    .init          = nec_pc98_init,
    .close         = nec_pc98_close,
    .reset         = nec_pc98_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t pc9821ap2_chipset_device = {
    .name          = "NEC PC-9821Ap2 memory controller",
    .internal_name = "pc9821ap2_chipset",
    .flags         = 0,
    .local         = PC98_MODEL_AP2,
    .init          = nec_pc98_init,
    .close         = nec_pc98_close,
    .reset         = nec_pc98_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t pc9821an_chipset_device = {
    .name          = "NEC PC-9821An memory controller",
    .internal_name = "pc9821an_chipset",
    .flags         = 0,
    .local         = PC98_MODEL_AP2,
    .init          = nec_pc98_init,
    .close         = nec_pc98_close,
    .reset         = nec_pc98_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
