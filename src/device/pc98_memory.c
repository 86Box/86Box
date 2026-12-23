/* NEC PC-98 RAM layout, DRAM row controller and saved configuration. */

#include <string.h>

#include "pc98_board.h"
#include "cpu.h"
#include <86box/chipset.h>
#include <86box/keyboard.h>
#include <86box/machine.h>
#include <86box/sound.h>
#include <86box/plat_unused.h>

static void
pc98_configure_ram_map(pc98_model_t model)
{
    /* The BX4 keeps the RAM under A0000h-FFFFFh for its BIOS shadow (see
     * nec_pc98.c) and reports installed memory less 1 MiB as extended; its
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
pc98_simm_pow2_floor(const pc98_mb_t *d, uint32_t v)
{
    uint32_t p = d->simm_max_bank;

    while (p > v)
        p >>= 1;
    return p;
}

static int
pc98_simm_is_an(const pc98_mb_t *d)
{
    return (d->model == PC98_MODEL_AP2) && (pc98_board_variant == PC98_VARIANT_AN);
}

static void
pc98_simm_layout(pc98_mb_t *d)
{
    const uint32_t total = (uint32_t) mem_size << 10;
    uint32_t       base;
    uint32_t       left;

    if (pc98_simm_is_an(d)) {
        d->simm_rows       = 4u;
        d->simm_sized_rows = 4u;
        d->simm_max_bank   = 0x02000000u;
        d->simm_flag_lo    = 0x71u;
        d->simm_flag_a5    = 0x2du;
        d->simm_fixed      = 0u;
    } else {
        d->simm_rows       = PC98_SIMM_ROWS;
        d->simm_sized_rows = PC98_SIMM_SIZED_ROWS;
        d->simm_max_bank   = 0x01000000u;
        d->simm_flag_lo    = 0x72u;
        d->simm_flag_a5    = 0x27u;
        d->simm_fixed      = pc98_simm_pow2_floor(d, total);
    }
    base          = d->simm_fixed;
    left          = total - d->simm_fixed;
    d->simm_banks = 0;
    while ((left >= (pc98_simm_is_an(d) ? 0x00400000u : 0x00100000u)) && (d->simm_banks < d->simm_rows)) {
        const uint32_t size = pc98_simm_pow2_floor(d, left);

        d->simm_bank_base[d->simm_banks] = base;
        d->simm_bank_size[d->simm_banks] = size;
        d->simm_banks++;
        base += size;
        left -= size;
    }
}

/* The rows the RAM layout implies: each bank decoded once, back to back. */
static void
pc98_simm_set_flat(pc98_mb_t *d)
{
    for (unsigned n = 0; n < d->simm_rows; n++) {
        if (n < d->simm_banks) {
            d->simm_start[n] = (uint8_t) (d->simm_bank_base[n] >> 20);
            d->simm_end[n]   = (uint8_t) (((d->simm_bank_base[n] + d->simm_bank_size[n]) >> 20) - 1u);
        } else {
            d->simm_start[n] = 0x7eu;
            d->simm_end[n]   = 0x00u;
        }
    }
}

static int
pc98_simm_is_flat(const pc98_mb_t *d)
{
    /* Unpopulated rows do not decode RAM, regardless of their register values. */
    for (unsigned n = 0; n < d->simm_banks; n++) {
        const uint8_t base_mib = (uint8_t) (d->simm_bank_base[n] >> 20);
        const uint8_t last_mib = (uint8_t) (((d->simm_bank_base[n] + d->simm_bank_size[n]) >> 20) - 1u);

        if (d->simm_start[n] != base_mib)
            return 0;
        /* The ITF writes inclusive last_mib during sizing, then saves and
         * restores last_mib + 1 via CG backup RAM on subsequent boots. */
        if ((d->simm_end[n] != last_mib) && (d->simm_end[n] != (uint8_t) (last_mib + 1u)))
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
pc98_escd_empty(pc98_mb_t *d)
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
pc98_simm_check_saved(pc98_mb_t *d)
{
    uint8_t *bram = d->video ? d->video->backup_ram : NULL;
    uint8_t  lo   = 0x72u;
    uint8_t  a5   = 0x28u;
    int      ok   = 1;

    if (!bram)
        return;
    if (!bram[pc98_simm_cg57_index(d->simm_flag_lo, d->simm_flag_a5)])
        return; /* sizing already requested */

    for (unsigned n = 0; n < d->simm_rows; n++) {
        const uint8_t start = bram[pc98_simm_cg57_index(lo, a5)];
        const uint8_t end   = bram[pc98_simm_cg57_index(lo, (uint8_t) (a5 + 2u))];

        if (n < d->simm_banks) {
            const uint8_t base_mib = (uint8_t) (d->simm_bank_base[n] >> 20);
            const uint8_t last_mib = (uint8_t) (((d->simm_bank_base[n] + d->simm_bank_size[n]) >> 20) - 1u);

            if ((start != base_mib) || ((end != last_mib) && (end != (uint8_t) (last_mib + 1u))))
                ok = 0;
        } else if ((n == d->simm_banks) && (n < d->simm_sized_rows)) {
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
        bram[pc98_simm_cg57_index(d->simm_flag_lo, d->simm_flag_a5)] = 0x00u;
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
pc98_escd_check_saved(pc98_mb_t *d)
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

static uint8_t *pc98_simm_ptr(const pc98_mb_t *d, uint32_t addr);

static void
pc98_simm_update(pc98_mb_t *d)
{
    /* At power-on only the fixed DRAM answers, wrapping above itself. */
    const int decode = d->simm_reset || !pc98_simm_is_flat(d);

    if (decode != d->simm_decoding) {
        d->simm_decoding = decode;
        if (decode) {
            if (d->simm_fixed > 0x00100000u)
                mem_mapping_set_addr(&ram_high_mapping, 0x00100000u, d->simm_fixed - 0x00100000u);
            else
                mem_mapping_disable(&ram_high_mapping);
            mem_mapping_enable(&d->simm_map);
        } else {
            const uint32_t total = (uint32_t) mem_size << 10;
            mem_mapping_disable(&d->simm_map);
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
        mem_mapping_t *map = &d->simm_exec[n];
        uint8_t *p = (decode && (d->simm_fixed || !d->simm_reset)) ? pc98_simm_ptr(d, (n + 1u) << 20) : NULL;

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
pc98_simm_ptr(const pc98_mb_t *d, uint32_t addr)
{
    const uint32_t mib = addr >> 20;

    if (addr < d->simm_fixed)
        return &ram[addr];
    if (d->simm_reset)
        return &ram[addr & (d->simm_fixed - 1u)];
    for (unsigned n = 0; n < d->simm_banks; n++) {
        if ((mib >= d->simm_start[n]) && (mib <= d->simm_end[n])) {
            const uint32_t off = (addr - ((uint32_t) d->simm_start[n] << 20)) % d->simm_bank_size[n];
            return &ram[d->simm_bank_base[n] + off];
        }
    }
    return NULL;
}

static uint8_t
pc98_simm_rb(uint32_t addr, void *priv)
{
    const uint8_t *p = pc98_simm_ptr((const pc98_mb_t *) priv, addr);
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
    uint8_t *p = pc98_simm_ptr((const pc98_mb_t *) priv, addr);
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

uint8_t
pc98_simm_in(uint16_t port, void *priv)
{
    const pc98_mb_t *d   = (const pc98_mb_t *) priv;
    const unsigned   row = d->simm_index & 0x7fu;

    if (port == 0x0530)
        return d->simm_index;
    if (row >= d->simm_rows)
        return 0xffu;
    return (d->simm_index & 0x80u) ? d->simm_end[row] : d->simm_start[row];
}

void
pc98_simm_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t     *d   = (pc98_mb_t *) priv;
    const unsigned row = d->simm_index & 0x7fu;

    if (port == 0x0530) {
        d->simm_index = val;
        return;
    }
    if (row >= d->simm_rows)
        return;
    if (d->simm_index & 0x80u)
        d->simm_end[row] = val;
    else
        d->simm_start[row] = val;
    d->simm_reset = 0;
    pc98_simm_update(d);
}

void
pc98_simm_reset(pc98_mb_t *d)
{
    if (d->model == PC98_MODEL_BX4) {
        /* Power-on: only the fixed DRAM answers, wrapping above itself,
         * until the ITF writes the first row register. */
        d->simm_index = 0;
        d->simm_reset = 1;
        pc98_simm_set_flat(d);
        pc98_simm_update(d);
    } else if (pc98_simm_is_an(d)) {
        /* The An has no DRAM below the rows; its ITF writes each row before
         * probing it, so start from the rows the layout implies. */
        d->simm_index = 0;
        d->simm_reset = 0;
        pc98_simm_set_flat(d);
        pc98_simm_update(d);
    }
}

void
pc98_memory_init(pc98_mb_t *d)
{
    pc98_configure_ram_map(d->model);
    if ((d->model == PC98_MODEL_BX4) || pc98_simm_is_an(d)) {
        uint32_t simm_base;

        pc98_simm_layout(d);
        simm_base = (d->simm_fixed > 0x00100000u) ? d->simm_fixed : 0x00100000u;
        pc98_simm_set_flat(d);
        pc98_simm_check_saved(d);
        if (d->model == PC98_MODEL_BX4)
            pc98_escd_check_saved(d);
        d->simm_decoding = -1;
        mem_mapping_add(&d->simm_map, simm_base, PC98_SIMM_TOP - simm_base,
                        pc98_simm_rb, pc98_simm_rw, pc98_simm_rl,
                        pc98_simm_wb, pc98_simm_ww, pc98_simm_wl,
                        NULL, 0, d);
        mem_mapping_disable(&d->simm_map);
        for (unsigned n = 0; n < PC98_SIMM_EXEC_MAPS; n++) {
            mem_mapping_add(&d->simm_exec[n], (n + 1u) << 20, 0x00100000u,
                            NULL, NULL, NULL, NULL, NULL, NULL,
                            NULL, 0, d);
            mem_mapping_disable(&d->simm_exec[n]);
        }
    }
}
