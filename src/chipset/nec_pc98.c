/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NEC PC-98 system board memory decoding: the banked IPL and flash
 *          ROMs, the BIOS shadow RAM and memory windows, the RAM layout and
 *          the DRAM row controller.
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
#include <86box/m_pc98.h>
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

#define PC98_SIMM_ROWS       10u
#define PC98_SIMM_SIZED_ROWS 6u /* rows the ITF probes for DRAM */
#define PC98_SIMM_EXEC_MAPS  255u

/* DRAM row controller (0530h index, 0531h data); see pc98_simm_*. */
typedef struct nec_pc98_simm_t {
    uint8_t       index;
    uint8_t       start[PC98_SIMM_ROWS];
    uint8_t       end[PC98_SIMM_ROWS];
    uint32_t      bank_size[PC98_SIMM_ROWS];
    uint32_t      bank_base[PC98_SIMM_ROWS];
    unsigned      banks;
    uint32_t      fixed;      /* DRAM below the rows, decoded flat */
    unsigned      rows;       /* row registers: BX4 10, An 4 */
    unsigned      sized_rows; /* rows the ITF probes for DRAM */
    uint32_t      max_bank;   /* largest DRAM bank a row holds */
    uint8_t       flag_lo;    /* CG 57xxh cell and line of the byte */
    uint8_t       flag_a5;    /* that is 0 when the ITF should size */
    int           decoding;
    int           reset; /* no row written since power-on */
    mem_mapping_t map;
    mem_mapping_t exec[PC98_SIMM_EXEC_MAPS];
} nec_pc98_simm_t;

struct nec_pc98_t {
    pc98_model_t   model;
    void          *video_dev; /* both set by nec_pc98_attach_video() */
    pc98_video_t  *video;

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

    nec_pc98_simm_t *simm; /* An, BX4 and Xe10 only */
    mem_mapping_t    da_ram_hole;     /* 80000h-9FFFFh when 861Eh bit5=0 */
    uint8_t          hole_15m_ctrl;   /* 043Bh */
    uint8_t          protect_mem_reg; /* 0567h: protect-memory registration */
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
 * the BIOS ROM whenever 043Dh selects the normal BIOS.  The BX4's other
 * 053Dh bits (2, 4, 6) are stored but not modelled.  The RAM is kept apart
 * from the 384 KiB hole backing that 86Box remaps to the top of memory.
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

    /* The BX4's bank 3 is the same kind of image as the Ap2's (55h AAh at
     * offset 9, 8 KiB summing to 00h). */
    if (!d->firmware_banks)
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
        pc9801_video_set_ems(d->video_dev, !!(val & 0x02u));
}

/* SETUP's onboard sound choice on the Ap2 and An, kept in the CG backup RAM.
 * Call this whenever the firmware may have finished changing it. */
void
nec_pc98_update_sound_switch(nec_pc98_t *d)
{
    if (!d || !d->video || !pc98_has(d->model, PC98_FEAT_ONBOARD_86))
        return;

    /* SETUP stores inverted sound bits at CG 5620h, line 4 (RAM 409h):
     * 0 = disabled, 2 = sound without BIOS, 3 = sound with BIOS.
     * The firmware treats the remaining encoding, 1, as 3. */
    const uint8_t sound = (uint8_t) ~d->video->backup_ram[0x409u] & 3u;
    pc98_86_set_internal_enabled(sound != 0);
    if (d->sound_bios.rom) {
        if (sound & 1u)
            mem_mapping_enable(&d->sound_bios.mapping);
        else
            mem_mapping_disable(&d->sound_bios.mapping);
    }
}

static void
pc98_configure_ram_map(pc98_model_t model)
{
    /* The BX4 keeps the RAM under A0000h-FFFFFh for its BIOS shadow (see
     * window_bank_out()) and reports installed memory less 1 MiB as extended; its
     * ITF sizes the DRAM by address wrap-around (see pc98_simm_*), which a
     * 384 KiB block remapped above the DRAM would break. */
    if ((model == PC98_MODEL_BX4) || ((model == PC98_MODEL_AP2) && (pc98_board_variant == PC98_VARIANT_AN)))
        return;

    /* 86Box already models the conventional A0000h-FFFFFh hole.  PC-98
     * installed-memory sizes exclude that 384 KiB aperture, so recover the
     * hidden backing at the top of installed RAM.  CPU upgrades with a
     * 32-bit address bus can place this backing above 16 MiB.
     *
     * Real DA (2026-12-10): 861Eh bit5=0 makes POST report 512KB + 1024KB
     * instead of 640KB + 1024KB, and DAMAP sees 80000h-9FFFFh as absent
     * (0/32) while the 640KB setting reads it as RAM (32/32).  The DA branch
     * below installs that 128KB hole. */
    mem_remap_top_extended(384);

#if PC98_LOG_ENABLED
    const unsigned ext_kb = (mem_size > 640) ? (unsigned) (mem_size - 640) : 0u;
    if (ext_kb)
        pc98_log("[PC98] RAM map: configured %dKB total; "
              "%uKB hole remapped at %08X\n",
              mem_size, ram_remapped_mapping.enable ? ram_remapped_mapping.size >> 10 : 0u,
              ram_remapped_mapping.base);
    else
        pc98_log("[PC98] RAM map: 640KB conventional only, no extended RAM "
              "(configured %dKB)\n",
              mem_size);
#endif
}

/*
 * BX4 DRAM row controller, 0530h (index) / 0531h (data).  No NEC
 * documentation; this follows the ITF's own use of it:
 *
 *   index n (0..9)     first MiB decoded by row n
 *   index 80h | n      last MiB decoded by row n
 *
 * The DRAM at the bottom of memory is not decoded by the rows.  At power-on
 * it is decoded flat and every address above it wraps back into it: the
 * ITF's first pass (F800:0B1B) writes zeros at 2, 4, 8 and 16 MiB and a
 * signature at 0, and takes the size from where the signature reappears.
 * F800:1211 then empties every row (start 7Eh, end 00h) and sizes the rows
 * one at a time above that memory: it sets row n's start just above what is
 * already found and its end to FEh (F800:0C12), repeats the alias test from
 * the row's start, and writes the end that matches (F800:0D60, ends +01h,
 * +03h, +07h, +0Fh for 2, 4, 8 and 16 MiB, table F800:0A0D).  A row that
 * finds no DRAM is left empty.  So a row wraps inside its DRAM bank, and
 * space no row decodes reads FFh.  The ITF later saves the registers in CG
 * backup RAM (F800:0DBA) and restores them on a warm boot (F800:0A69).
 * Without the wrap, the zeros the ITF expects past the end of RAM read FFh
 * and POST printed MEMORY ERROR at the first probe above RAM.
 *
 * The real bank sizes depend on the fitted SIMMs, which the machine
 * configuration does not describe, so the installed RAM is laid out as the
 * largest power-of-two bank up to 16 MiB at the bottom, then further
 * power-of-two banks up to 16 MiB, largest first, each in 86Box's RAM array
 * right after the previous one.  While the rows map those banks back to back
 * (the normal state after POST) the ordinary flat RAM mapping stays in
 * place; otherwise a decoding mapping replaces it from 1 MiB to 256 MiB.
 * It reaches past the 64 MiB maximum because the ITF probes a row up to its
 * start + 16 MiB while the row's end is still FEh: with 64 MiB the last row
 * starts at 48 MiB and is probed at 64 MiB, and a mapping that stopped there
 * read FFh and POST printed MEMORY ERROR 0004000000.
 */
/*
 * The PC-9821An uses the same registers with no DRAM below the rows: it has
 * no memory on the board, only four rows (two pairs of double-sided 72-pin
 * SIMMs) of 4, 8, 16 or 32 MiB, row 0 starting at 0.  Its ITF (bank 4
 * 2B68h-2C3Ch) sets row n's start just above the DRAM found so far and its
 * end to FFh (one 16-bit OUT to 0530h), writes zeros at start + 0, 4, 8 and
 * 16 MiB and a 16-byte signature at the start, and takes the bank size from
 * the first of those where the signature reappears (32 MiB if none); a row
 * whose start does not read back the signature is left empty, with its end
 * just below its start.  Only one half of the signature failing (dwords 0
 * and 2, or 1 and 3: one SIMM of a pair) is SIMM SETTING ERROR.  It saves
 * the rows, as the BX4 does, in CG 5772h/5773h (2C73h) and restores them
 * (2AC8h) unless SDIP 5612h line 7 bit 2 is set or CG 5771h line 2Dh reads
 * 0 (2A9Fh-2AC5h).  The installed RAM is laid out in power-of-two banks of
 * up to 32 MiB from address 0, largest first; what four such banks cannot
 * hold is left out.  Below 1 MiB row 0 is the RAM itself, so the decoding
 * mapping starts at 1 MiB.
 */
#define PC98_SIMM_TOP      ((PC98_SIMM_EXEC_MAPS + 1u) << 20)

static uint32_t
pc98_simm_pow2_floor(const nec_pc98_t *d, uint32_t v)
{
    uint32_t p = d->simm->max_bank;

    while (p > v)
        p >>= 1;
    return p;
}

static int
pc98_simm_is_an(const nec_pc98_t *d)
{
    return (d->model == PC98_MODEL_AP2) && (pc98_board_variant == PC98_VARIANT_AN);
}

static void
pc98_simm_layout(nec_pc98_t *d)
{
    const uint32_t total = (uint32_t) mem_size << 10;
    uint32_t       base;
    uint32_t       left;

    if (pc98_simm_is_an(d)) {
        d->simm->rows       = 4u;
        d->simm->sized_rows = 4u;
        d->simm->max_bank   = 0x02000000u;
        d->simm->flag_lo    = 0x71u;
        d->simm->flag_a5    = 0x2du;
        d->simm->fixed      = 0u;
    } else {
        d->simm->rows       = PC98_SIMM_ROWS;
        d->simm->sized_rows = PC98_SIMM_SIZED_ROWS;
        d->simm->max_bank   = 0x01000000u;
        d->simm->flag_lo    = 0x72u;
        d->simm->flag_a5    = 0x27u;
        d->simm->fixed      = pc98_simm_pow2_floor(d, total);
    }
    base          = d->simm->fixed;
    left          = total - d->simm->fixed;
    d->simm->banks = 0;
    while ((left >= (pc98_simm_is_an(d) ? 0x00400000u : 0x00100000u)) && (d->simm->banks < d->simm->rows)) {
        const uint32_t size = pc98_simm_pow2_floor(d, left);

        d->simm->bank_base[d->simm->banks] = base;
        d->simm->bank_size[d->simm->banks] = size;
        d->simm->banks++;
        base += size;
        left -= size;
    }
}

/* The rows the RAM layout implies: each bank decoded once, back to back. */
static void
pc98_simm_set_flat(nec_pc98_t *d)
{
    for (unsigned n = 0; n < d->simm->rows; n++) {
        if (n < d->simm->banks) {
            d->simm->start[n] = (uint8_t) (d->simm->bank_base[n] >> 20);
            d->simm->end[n]   = (uint8_t) (((d->simm->bank_base[n] + d->simm->bank_size[n]) >> 20) - 1u);
        } else {
            d->simm->start[n] = 0x7eu;
            d->simm->end[n]   = 0x00u;
        }
    }
}

static int
pc98_simm_is_flat(const nec_pc98_t *d)
{
    /* Unpopulated rows do not decode RAM, regardless of their register values. */
    for (unsigned n = 0; n < d->simm->banks; n++) {
        const uint8_t base_mib = (uint8_t) (d->simm->bank_base[n] >> 20);
        const uint8_t last_mib = (uint8_t) (((d->simm->bank_base[n] + d->simm->bank_size[n]) >> 20) - 1u);

        if (d->simm->start[n] != base_mib)
            return 0;
        /* The ITF writes inclusive last_mib during sizing, then saves and
         * restores last_mib + 1 via CG backup RAM on subsequent boots. */
        if ((d->simm->end[n] != last_mib) && (d->simm->end[n] != (uint8_t) (last_mib + 1u)))
            return 0;
    }
    return 1;
}

/* Byte of the 57xxh CG backup RAM cell that the ITF reaches with code
 * 57h:lo at port A1h/A3h and line/LR value a5 at port A5h. */
static uint32_t
pc98_simm_cg57_index(uint8_t lo, uint8_t a5)
{
    return 0x1000u + ((uint32_t) lo << 5) + ((uint32_t) (a5 & 0x0fu) << 1) + (((a5 >> 5) & 1u) ^ 1u);
}

/* Backup RAM index of byte off of the ESCD, for its first 1792 bytes: CG
 * 5610h-567Fh lines 20h-2Fh (bank 0 offset 03EBh). */
#define PC98_ESCD_LOW_SIZE 0x0700u
#define PC98_ESCD_INDEX(off) (0x0200u + (((off) >> 4) << 5) + (((off) & 0x0fu) << 1))

/* Have the ITF build the ESCD again: it does so when the length is 0. */
static void
pc98_escd_empty(nec_pc98_t *d)
{
    d->video->backup_ram[PC98_ESCD_INDEX(0u)] = 0x00u;
    d->video->backup_ram[PC98_ESCD_INDEX(1u)] = 0x00u;
    d->video->backup_ram_dirty                = true;
}

/*
 * On every reset the ITF (F800:0A3B) restores the row registers from the CG
 * backup RAM, unless CG 5772h line 27h is 00h, in which case it sizes the
 * DRAM again (F800:0B1B).  It takes the memory size from the backup RAM too
 * (CG 5771h lines 2Dh-2Fh, F800:0EBD), without testing it.  The saved rows
 * are only valid for the SIMMs that were fitted when they were written, so
 * a backup RAM image from another memory size made POST report that size:
 * with 64 MiB saved and 32 MiB configured it reported 64 MiB, two rows of
 * which decode no DRAM.  Ask for a new sizing pass when the saved rows do
 * not describe the current layout.
 *
 * The rows are saved as start/end pairs from 5772h line 28h: two rows in
 * 5772h, then four each in 5773h and 5774h from line 20h (F800:0A8C).  The
 * saved end is exclusive.  The ITF sizes the first six rows only (F800:0C04),
 * and a row that finds no DRAM is left empty, starting where the DRAM found
 * so far ends.  With 2, 4, 8 or 16 MiB every row is empty and that start
 * address is the only record of the size the rows were made for.
 */
static void
pc98_simm_check_saved(nec_pc98_t *d)
{
    uint8_t *bram = d->video ? d->video->backup_ram : NULL;
    uint8_t  lo   = 0x72u;
    uint8_t  a5   = 0x28u;
    int      ok   = 1;

    if (!bram)
        return;
    if (!bram[pc98_simm_cg57_index(d->simm->flag_lo, d->simm->flag_a5)])
        return; /* sizing already requested */

    for (unsigned n = 0; n < d->simm->rows; n++) {
        const uint8_t start = bram[pc98_simm_cg57_index(lo, a5)];
        const uint8_t end   = bram[pc98_simm_cg57_index(lo, (uint8_t) (a5 + 2u))];

        if (n < d->simm->banks) {
            const uint8_t base_mib = (uint8_t) (d->simm->bank_base[n] >> 20);
            const uint8_t last_mib = (uint8_t) (((d->simm->bank_base[n] + d->simm->bank_size[n]) >> 20) - 1u);

            if ((start != base_mib) || ((end != last_mib) && (end != (uint8_t) (last_mib + 1u))))
                ok = 0;
        } else if ((n == d->simm->banks) && (n < d->simm->sized_rows)) {
            if ((start != (uint8_t) (mem_size >> 10)) || (end > start))
                ok = 0;
        } else if ((start != 0x7eu) && (end > start))
            ok = 0;

        a5 += 4u;
        if ((n == 1u) || (n == 5u)) {
            lo++;
            a5 = 0x20u;
        }
    }

    if (!ok) {
        pc98_log("[PC98] saved DRAM rows do not match %d KB, requesting sizing\n", mem_size);
        bram[pc98_simm_cg57_index(d->simm->flag_lo, d->simm->flag_a5)] = 0x00u;
        if (!pc98_simm_is_an(d))
            pc98_escd_empty(d); /* it lists the memory ranges too */
    }
}

/*
 * The ITF lists the system board's own resources for plug and play in slot 0
 * of the ESCD (F800:1D67-2192), which the backup RAM keeps.  It reuses the
 * saved one on every boot, unless it is empty or the setup program was
 * entered (F800:1D34).  On the real board only the setup program and the
 * drives change those resources; here the configuration does too, and a
 * saved ESCD went on reserving what was removed, or left out what was added:
 *   - the 2nd CCU: 238h-23Fh (F800:1F5D) and IRQ 5 (F800:1E85), listed if the
 *     setup program's item (bit 3 of CG 5620h line 0Ch) is set.  The ITF does
 *     not look at the 063Dh strap here, and the menu hides the item when the
 *     strap is clear, so first set the item to not used if COM4 is disabled;
 *   - the built-in sound: its IRQ and DMA channel, 0F40h-0F49h and others
 *     (F800:1E4E, 1F3B), listed if its codec answers and the setup program
 *     has it enabled (bit 1 of CG 5620h line 04h clear);
 *   - IRQ 9 (F800:1E43), listed if an onboard IDE bank has a device.
 * Empty the ESCD if it does not match.  pc98_simm_check_saved() does so for
 * the memory ranges.
 */
#define PC98_CG5620_LINE_04 0x0409u
#define PC98_CG5620_LINE_0C 0x0419u

static void
pc98_escd_check_saved(nec_pc98_t *d)
{
    uint8_t *bram    = d->video ? d->video->backup_ram : NULL;
    int      has_ccu = 0;
    int      has_snd = 0;
    int      has_ide = 0;

    if (bram == NULL)
        return;

    if ((pc98_board_variant == PC98_VARIANT_XE10) && !pc98_has_ccu2() &&
        (bram[PC98_CG5620_LINE_0C] != 0xffu) && (bram[PC98_CG5620_LINE_0C] & 0x08u)) {
        bram[PC98_CG5620_LINE_0C] &= (uint8_t) ~0x08u;
        d->video->backup_ram_dirty = true;
    }

#define ESCD_B(off) bram[PC98_ESCD_INDEX(off)]
#define ESCD_W(off) ((unsigned) ESCD_B(off) | ((unsigned) ESCD_B((off) + 1u) << 8))
    if ((ESCD_W(0u) == 0u) || (ESCD_B(2u) != 'A') || (ESCD_B(3u) != 'C') ||
        (ESCD_B(4u) != 'F') || (ESCD_B(5u) != 'G'))
        return; /* empty or never written: the ITF builds it */

    /* Slot 0: its length, 10 more header bytes, then functions, each a word
     * with the length of the rest, two bytes, the flags of the lists that
     * follow (bit 1 memory, 2 IRQ, 3 DMA, 4 I/O ports) and those lists.  Bit
     * 7 of an entry's first byte says that another entry follows. */
    const unsigned slot_end = 12u + ESCD_W(12u);
    unsigned       func     = 24u;

    while ((slot_end <= PC98_ESCD_LOW_SIZE) && ((func + 5u) <= slot_end) && (ESCD_W(func) != 0u)) {
        static const uint8_t entry_size[4] = { 7, 2, 2, 3 };
        const unsigned       func_end      = func + 2u + ESCD_W(func);
        const uint8_t        flags         = ESCD_B(func + 4u);
        unsigned             pos           = func + 5u;

        if (func_end > slot_end)
            break;
        for (unsigned list = 0; list < 4u; list++) {
            int more = (flags >> (list + 1u)) & 1;

            while (more && ((pos + entry_size[list]) <= func_end)) {
                const uint8_t first = ESCD_B(pos);

                if ((list == 1u) && ((first & 0x0fu) == 9u))
                    has_ide = 1;
                else if ((list == 3u) && (ESCD_W(pos + 1u) == 0x0238u))
                    has_ccu = 1;
                else if ((list == 3u) && (ESCD_W(pos + 1u) == 0x0f40u))
                    has_snd = 1;
                more = first & 0x80u;
                pos += entry_size[list];
            }
        }
        func = func_end;
    }
#undef ESCD_W
#undef ESCD_B

    const int want_ccu = !!(bram[PC98_CG5620_LINE_0C] & 0x08u);
    const int want_snd = (sound_card_current[0] == SOUND_INTERNAL) && !(bram[PC98_CG5620_LINE_04] & 0x02u);
    const int want_ide = pc98_onboard_ide_present(0) || pc98_onboard_ide_present(1);

    if ((has_ccu != want_ccu) || (has_snd != want_snd) || (has_ide != want_ide)) {
        pc98_log("[PC98] saved ESCD does not match the board (CCU %d/%d, sound %d/%d, IDE %d/%d), emptying it\n",
                 has_ccu, want_ccu, has_snd, want_snd, has_ide, want_ide);
        pc98_escd_empty(d);
    }
}

static uint8_t *pc98_simm_ptr(const nec_pc98_t *d, uint32_t addr);

static void
pc98_simm_update(nec_pc98_t *d)
{
    /* At power-on only the fixed DRAM answers, wrapping above itself. */
    const int decode = d->simm->reset || !pc98_simm_is_flat(d);

    if (decode != d->simm->decoding) {
        d->simm->decoding = decode;
        if (decode) {
            if (d->simm->fixed > 0x00100000u)
                mem_mapping_set_addr(&ram_high_mapping, 0x00100000u, d->simm->fixed - 0x00100000u);
            else
                mem_mapping_disable(&ram_high_mapping);
            mem_mapping_enable(&d->simm->map);
        } else {
            const uint32_t total = (uint32_t) mem_size << 10;
            mem_mapping_disable(&d->simm->map);
            if (total > 0x00100000u)
                mem_mapping_set_addr(&ram_high_mapping, 0x00100000u, total - 0x00100000u);
            else
                mem_mapping_disable(&ram_high_mapping);
        }
    }
    /* Row boundaries and bank wraps are MiB-aligned. Keep direct pointers
       for each decoded MiB so instruction fetches and page-table walks use
       the same RAM as the handlers, including during non-flat decoding. */
    for (unsigned n = 0; n < PC98_SIMM_EXEC_MAPS; n++) {
        mem_mapping_t *map = &d->simm->exec[n];
        uint8_t *p = (decode && (d->simm->fixed || !d->simm->reset)) ? pc98_simm_ptr(d, (n + 1u) << 20) : NULL;

        if (p) {
            if (map->exec != p)
                mem_mapping_set_exec(map, p);
            if (!map->enable)
                mem_mapping_enable(map);
        } else if (map->enable)
            mem_mapping_disable(map);
    }
    flushmmucache();
}

static uint8_t *
pc98_simm_ptr(const nec_pc98_t *d, uint32_t addr)
{
    const uint32_t mib = addr >> 20;

    if (addr < d->simm->fixed)
        return &ram[addr];
    if (d->simm->reset)
        return &ram[addr & (d->simm->fixed - 1u)];
    for (unsigned n = 0; n < d->simm->banks; n++) {
        if ((mib >= d->simm->start[n]) && (mib <= d->simm->end[n])) {
            const uint32_t off = (addr - ((uint32_t) d->simm->start[n] << 20)) % d->simm->bank_size[n];
            return &ram[d->simm->bank_base[n] + off];
        }
    }
    return NULL;
}

static uint8_t
pc98_simm_rb(uint32_t addr, void *priv)
{
    const uint8_t *p = pc98_simm_ptr((const nec_pc98_t *) priv, addr);
    return p ? *p : 0xffu;
}

static uint16_t
pc98_simm_rw(uint32_t addr, void *priv)
{
    return (uint16_t) (pc98_simm_rb(addr, priv) | ((uint16_t) pc98_simm_rb(addr + 1u, priv) << 8));
}

static uint32_t
pc98_simm_rl(uint32_t addr, void *priv)
{
    return (uint32_t) pc98_simm_rw(addr, priv) | ((uint32_t) pc98_simm_rw(addr + 2u, priv) << 16);
}

static void
pc98_simm_wb(uint32_t addr, uint8_t val, void *priv)
{
    uint8_t *p = pc98_simm_ptr((const nec_pc98_t *) priv, addr);
    if (p)
        *p = val;
}

static void
pc98_simm_ww(uint32_t addr, uint16_t val, void *priv)
{
    pc98_simm_wb(addr, (uint8_t) val, priv);
    pc98_simm_wb(addr + 1u, (uint8_t) (val >> 8), priv);
}

static void
pc98_simm_wl(uint32_t addr, uint32_t val, void *priv)
{
    pc98_simm_ww(addr, (uint16_t) val, priv);
    pc98_simm_ww(addr + 2u, (uint16_t) (val >> 16), priv);
}

static uint8_t
pc98_simm_in(uint16_t port, void *priv)
{
    const nec_pc98_t *d   = (const nec_pc98_t *) priv;
    const unsigned   row = d->simm->index & 0x7fu;

    if (port == 0x0530)
        return d->simm->index;
    if (row >= d->simm->rows)
        return 0xffu;
    return (d->simm->index & 0x80u) ? d->simm->end[row] : d->simm->start[row];
}

static void
pc98_simm_out(uint16_t port, uint8_t val, void *priv)
{
    nec_pc98_t     *d   = (nec_pc98_t *) priv;
    const unsigned row = d->simm->index & 0x7fu;

    if (port == 0x0530) {
        d->simm->index = val;
        return;
    }
    if (row >= d->simm->rows)
        return;
    if (d->simm->index & 0x80u)
        d->simm->end[row] = val;
    else
        d->simm->start[row] = val;
    d->simm->reset = 0;
    pc98_simm_update(d);
}

static void
pc98_simm_reset(nec_pc98_t *d)
{
    if (!d->simm)
        return;
    if (d->model == PC98_MODEL_BX4) {
        /* Power-on: only the fixed DRAM answers, wrapping above itself,
         * until the ITF writes the first row register. */
        d->simm->index = 0;
        d->simm->reset = 1;
        pc98_simm_set_flat(d);
        pc98_simm_update(d);
    } else {
        /* The An has no DRAM below the rows; its ITF writes each row before
         * probing it, so start from the rows the layout implies. */
        d->simm->index = 0;
        d->simm->reset = 0;
        pc98_simm_set_flat(d);
        pc98_simm_update(d);
    }
}

static void
pc98_simm_init(nec_pc98_t *d)
{
    uint32_t simm_base;

    d->simm = (nec_pc98_simm_t *) calloc(1, sizeof(*d->simm));
    if (!d->simm)
        return;

    pc98_simm_layout(d);
    simm_base = (d->simm->fixed > 0x00100000u) ? d->simm->fixed : 0x00100000u;
    pc98_simm_set_flat(d);
    pc98_simm_check_saved(d);
    if (d->model == PC98_MODEL_BX4)
        pc98_escd_check_saved(d);
    d->simm->decoding = -1;
    mem_mapping_add(&d->simm->map, simm_base, PC98_SIMM_TOP - simm_base,
                    pc98_simm_rb, pc98_simm_rw, pc98_simm_rl,
                    pc98_simm_wb, pc98_simm_ww, pc98_simm_wl,
                    NULL, 0, d);
    mem_mapping_disable(&d->simm->map);
    for (unsigned n = 0; n < PC98_SIMM_EXEC_MAPS; n++) {
        mem_mapping_add(&d->simm->exec[n], (n + 1u) << 20, 0x00100000u,
                        NULL, NULL, NULL, NULL, NULL, NULL,
                        NULL, 0, d);
        mem_mapping_disable(&d->simm->exec[n]);
    }
    io_sethandler(0x0530, 2, pc98_simm_in, NULL, NULL, pc98_simm_out, NULL, NULL, d);
}

/* PC-9821 15-16 MB memory hole control, port 043Bh.
 * Bit 2 (0x04) = 1 maps RAM at 00F00000h-00FFFFFFh; 0 opens the hole to
 * external devices (PEGC linear VRAM and high IPL). */
static void
pc98_apply_15m_hole(const nec_pc98_t *d)
{
    const uint32_t ram_top = ((uint32_t) mem_size << 10) +
                             (ram_remapped_mapping.enable ? ram_remapped_mapping.size : 0u);

    if (d->hole_15m_ctrl & 0x04u) {
        if (ram_top > 0x00f00000u) {
            const uint32_t ram_end = (ram_top < 0x01000000u) ? ram_top : 0x01000000u;
            mem_set_mem_state(0x00f00000u, ram_end - 0x00f00000u,
                              MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
            if (ram_end < 0x01000000u)
                mem_set_mem_state(ram_end, 0x01000000u - ram_end,
                                  MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
        } else {
            mem_set_mem_state(0x00f00000u, 0x00100000u,
                              MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
        }
    } else {
        mem_set_mem_state(0x00f00000u, 0x00100000u,
                          MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
    }
    flushmmucache();
}

static uint8_t
pc98_hole_15m_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const nec_pc98_t *) priv)->hole_15m_ctrl & 0x04u;
}

static void
pc98_hole_15m_out(uint16_t port, uint8_t val, void *priv)
{
    nec_pc98_t *d = (nec_pc98_t *) priv;
    (void) port;
    d->hole_15m_ctrl = val & 0x04u;
    pc98_apply_15m_hole(d);
}

/* DA 861Eh bit5=0 removes the 128KB at 80000h-9FFFFh: the real machine
 * reads/writes it as absent (DAMAP LOW 0/32), while bit5=1 maps it as the
 * top 128KB of the 640KB base (32/32).  Reads return open-bus FFh and writes
 * are discarded, which is how the 86Box memory core exposes an absent range. */
static uint8_t
pc98_da_ram_hole_read_b(uint32_t addr, void *priv)
{
    (void) addr;
    (void) priv;
    return 0xffu;
}

static uint16_t
pc98_da_ram_hole_read_w(uint32_t addr, void *priv)
{
    (void) addr;
    (void) priv;
    return 0xffffu;
}

static uint32_t
pc98_da_ram_hole_read_l(uint32_t addr, void *priv)
{
    (void) addr;
    (void) priv;
    return 0xffffffffu;
}

static void
pc98_da_ram_hole_write_b(uint32_t addr, uint8_t val, void *priv)
{
    (void) addr;
    (void) val;
    (void) priv;
}

static void
pc98_da_ram_hole_write_w(uint32_t addr, uint16_t val, void *priv)
{
    (void) addr;
    (void) val;
    (void) priv;
}

static void
pc98_da_ram_hole_write_l(uint32_t addr, uint32_t val, void *priv)
{
    (void) addr;
    (void) val;
    (void) priv;
}

void
nec_pc98_set_da_ram_hole(nec_pc98_t *d, int open)
{
    if (!d || (d->model != PC98_MODEL_DA))
        return;
    if (open)
        mem_mapping_enable(&d->da_ram_hole);
    else
        mem_mapping_disable(&d->da_ram_hole);
}

static uint8_t
pc98_protect_mem_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const nec_pc98_t *) priv)->protect_mem_reg;
}

static void
pc98_protect_mem_out(uint16_t port, uint8_t val, void *priv)
{
    (void) port;
    ((nec_pc98_t *) priv)->protect_mem_reg = val;
}

/* The memory map needs the video device, which holds the battery-backed CG
 * RAM with the firmware's settings.  The mappings also have to follow the
 * video device's: the DRAM rows overlap the PEGC frame buffer at F00000h.
 * That device is added after this one, so the machine connects the two once
 * both exist, before it adds the motherboard. */
void
nec_pc98_attach_video(nec_pc98_t *d, void *video)
{
    d->video_dev = video;
    d->video     = pc9801_video_get_core(video);
    nec_pc98_update_sound_switch(d);

    pc98_configure_ram_map(d->model);
    io_sethandler(0x0567, 1, pc98_protect_mem_in, NULL, NULL, pc98_protect_mem_out, NULL, NULL, d);
    if (pc98_has(d->model, PC98_FEAT_EXT_IO))
        io_sethandler(0x043b, 1, pc98_hole_15m_in, NULL, NULL,
                      pc98_hole_15m_out, NULL, NULL, d);
    if (d->model == PC98_MODEL_DA) {
        mem_mapping_add(&d->da_ram_hole, 0x80000u, 0x20000u,
                        pc98_da_ram_hole_read_b, pc98_da_ram_hole_read_w, pc98_da_ram_hole_read_l,
                        pc98_da_ram_hole_write_b, pc98_da_ram_hole_write_w, pc98_da_ram_hole_write_l,
                        NULL, MEM_MAPPING_INTERNAL, d);
        mem_mapping_disable(&d->da_ram_hole);
    }
    if ((d->model == PC98_MODEL_BX4) || pc98_simm_is_an(d))
        pc98_simm_init(d);
}

void *
nec_pc98_get_video(const nec_pc98_t *d)
{
    return d->video_dev;
}

/* Called from the board's reset, once its registers are back to their
 * power-on values. */
void
nec_pc98_reset_board(nec_pc98_t *d)
{
    pc98_simm_reset(d);
    if (pc98_has(d->model, PC98_FEAT_EXT_IO)) {
        d->hole_15m_ctrl = 0x00;
        pc98_apply_15m_hole(d);
    }
    d->protect_mem_reg = 0x00;
}

static void
nec_pc98_reset(void *priv)
{
    nec_pc98_t *d = (nec_pc98_t *) priv;

    nec_pc98_update_sound_switch(d);
    d->ipl_bank   = 0;
    d->flash_bank = 0xffu;
    if (pc98_has(d->model, PC98_FEAT_BIOS_SHADOW) && d->firmware_banks) {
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
    free(d->simm);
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
    if (pc98_has(d->model, PC98_FEAT_EXT_IO) || (is386 && !cpu_16bitbus))
        mem_mapping_add(&d->ipl_reset_map, 0xfffe8000u, PC98_IPL_WINDOW_SIZE,
                        ipl_rb, ipl_rw, ipl_rl, NULL, NULL, NULL,
                        NULL, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, d);

    if (pc98_has(d->model, PC98_FEAT_BIOS_SHADOW)) {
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
    io_sethandler(0x0463, 1, pc98_has(d->model, PC98_FEAT_BIOS_SHADOW) ? window_a_bank_in : NULL, NULL, NULL,
                  window_a_bank_out, NULL, NULL, d);

    pc98_install_ide_bios(d);

    if (pc98_has(d->model, PC98_FEAT_BIOS_SHADOW) && d->firmware_banks) {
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
    if (pc98_has(d->model, PC98_FEAT_EXT_IO))
        io_sethandler(0x043f, 1, NULL, NULL, NULL, pc98_flash_bank_out, NULL, NULL, d);

    if (pc98_has(d->model, PC98_FEAT_ONBOARD_86) && d->firmware_banks)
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
