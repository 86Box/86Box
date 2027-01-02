/* NEC PC-98 character generator, font ROM and writable glyphs. */

#include <stdlib.h>
#include <string.h>
#include "vid_pc98_core.h"

static uint16_t
pc98_raw_kanji_tile(uint16_t tile)
{
    /* MAME bitswap<16>(tile,15,14,13,12,11,7,6,5,10,9,8,4,3,2,1,0). */
    return (uint16_t) ((tile & 0xf81fu) | ((tile & 0x00e0u) << 3) | ((tile & 0x0700u) >> 3));
}

int
pc98_video_install_font_set(pc98_video_t *v, const uint8_t *dump, size_t size,
                            const uint8_t *raw_kanji, size_t raw_size)
{
    if (!dump || size != PC98_FONT_DUMP_SIZE)
        return -2;
    if (raw_kanji && raw_size != PC98_RAW_KANJI_SIZE)
        return -2;

    uint8_t *buf = (uint8_t *) malloc(PC98_FONT_ADDRESS_SIZE);
    if (!buf)
        return -4;

    memset(buf, 0xff, PC98_FONT_ADDRESS_SIZE);

    /* The VX and DA take rows 01h-07h from the four 24256C ROMs. */
    if (raw_kanji) {
        for (uint32_t tile = 0; tile < PC98_RAW_KANJI_SIZE / 0x20u; tile++) {
            const size_t src = (size_t) pc98_raw_kanji_tile((uint16_t) tile) << 5;
            memcpy(buf + ((size_t) tile << 5), raw_kanji + src, 0x20u);
        }
    }
    memcpy(buf, dump, 0x1800u);

    /* After the ANK fonts, each CG row holds columns 20h-7Fh.
     * Interleave the two 16-byte halves of each glyph for the CG bus. */
    for (unsigned row = raw_kanji ? 8 : 1; row < 0x80; row++) {
        uint8_t *dst = buf + (row << 13);

        memset(dst, 0, 0x1000);
        if (row > 0x5c || (raw_kanji && (row == 8 || row == 0x0e || row == 0x0f)))
            continue;

        const uint8_t *src = dump + 0x1800 + (row - 1) * 0xc00;
        for (unsigned col = 0x20; col < 0x80; col++, src += 32) {
            for (unsigned line = 0; line < 16; line++) {
                dst[col * 32 + 2 * line]     = src[line];
                dst[col * 32 + 2 * line + 1] = src[line + 16];
            }
        }
    }

    if (v->owns_font)
        free(v->font_rom);
    v->font_rom       = buf;
    v->font_dump_size = PC98_FONT_DUMP_SIZE;
    v->owns_font      = 1;
    return 0;
}

/*
 * One decoder for both CG windows.
 *
 * The character generator is reachable two ways, and the VX firmware uses
 * both: the A4000h memory window, where the scanline comes from the address
 * bus, and the port pair A5h/A9h, where it comes from the A5h latch.  The
 * CG BIOS at FEB73h/FEC51h writes gaiji through one and reads them back
 * through the other.
 *
 * `line` is the doubled scanline (0, 2, ... 30) as latched from A5h bits
 * 3:0, and `lr` the left/right half from A5h bit 5.  The selection rules,
 * in the order the hardware applies them:
 *
 *   low code byte == 0   an ANK (single-byte) character, whose code is the
 *                        HIGH byte; 8x8 or 8x16 according to FONTSEL.  ROM.
 *   code & 7c00 == 0800  the 8x16 single-byte area. The VX/DA mirror
 *                        its left half, the PC-9821 decodes both halves.
 *   code 56xx / 57xx     the programmable character area.  RAM.
 *   anything else        ordinary kanji.  ROM.
 */
uint32_t
pc98_cg_offset(const pc98_video_t *v, uint32_t line, uint32_t lr,
               int *writable)
{
    const uint32_t line_index = (line >> 1) & 0x0fu;

    if (writable)
        *writable = 0;

    /* ANK: the code sits in the high byte and the bank depends on FONTSEL. */
    if (!(v->font_addr & 0x00ffu)) {
        const unsigned char_size = v->video_ff[3] ? 1u : 0u;
        const uint32_t idx       = ((uint32_t) (v->font_addr >> 8) * (8u << char_size)) + (char_size * 0x800u) + line_index;
        return idx & (PC98_FONT_ADDRESS_SIZE - 1u);
    }

    uint32_t off = (uint32_t) (v->font_addr & 0x7f7f) << 5;
    off |= line & 0x1eu;

    if ((v->font_addr & 0x7c00u) == 0x0800u && !pc98_has(v->model, PC98_FEAT_9821_CG))
        return off & (PC98_FONT_ADDRESS_SIZE - 1u);

    off |= lr & 1u;

    /* KAC (68h reg 5) only arbitrates the CG RAM between the display and the
     * host; it does not move the host's view.  NEC's own INT 18h AH=14h reads
     * gaiji back through this window in code-access mode. */
    if (((v->font_addr & 0xff00u) == 0x5600u || (v->font_addr & 0xff00u) == 0x5700u) && writable)
        *writable = 1;

    return off & (PC98_FONT_ADDRESS_SIZE - 1u);
}

uint32_t
pc98_font_window_offset(const pc98_video_t *v)
{
    return pc98_cg_offset(v, v->font_line, v->font_lr, NULL);
}

/*
 * Decode an access through the A4000h character-generator memory window.
 *
 * Ordinary kanji use the CPU byte lane to select the glyph half.
 * A5h bit 5 selects the half for special and programmable characters.
 * On the PC-9821V200 this also selects the odd lane's data for rows
 * 09h-0Bh and 59h-5Ch.
 */
static uint32_t
pc98_cg_window_offset(const pc98_video_t *v, uint32_t window_off,
                      int *writable)
{
    const unsigned row      = v->font_addr >> 8;
    const bool     extended = (row >= 0x09 && row <= 0x0b) || (row >= 0x59 && row <= 0x5c);
    const bool     latched  = (row & 0x7c) == 0x0c || row == 0x56 || row == 0x57 ||
                              (extended && (window_off & 1u) && pc98_has(v->model, PC98_FEAT_9821_CG));

    return pc98_cg_offset(v, window_off & 0x1eu, latched ? v->font_lr : (window_off & 1u), writable);
}

static uint8_t *
pc98_cg_backup_byte(const pc98_video_t *v, uint32_t off)
{
    if (!v->backup_ram || !v->cg_backup_select)
        return NULL;

    /* These are addresses on the CG bus.  While the board selects the backup
     * RAM (Ap2 SDIP 8E1Eh bit 2), the 56xx and 57xx cells reach it instead of
     * the gaiji RAM.  The BIOS sets that bit around every access to its
     * settings and clears it before it wipes the gaiji at POST. */
    if (off >= 0xac000u && off < 0xad000u)
        return &v->backup_ram[off - 0xac000u];
    if (off >= 0xae000u && off < 0xaf000u)
        return &v->backup_ram[off - 0xad000u];


    return NULL;
}

/* V200, JIS98 H/X/Y/F/V: continuous reads of unpopulated rows
 * follow the display fetch, including hidden and reversed cells.
 * The last byte persists through horizontal and vertical blanking. */
static uint8_t
pc98_cg_display_byte(const pc98_video_t *v)
{
    const upd7220_t *g = &v->text_gdc;
    if (!v->cg_columns)
        return 0;

    /* The bus clock can wrap within a rendered line after a mode change.
     * A text cell spans two clocks, doubled in 40-column mode. */
    uint32_t h = g->bus_hclock;
    if (h < v->cg_line_start)
        h += 2u * (g->aw + g->hfp + g->hs + g->hbp);
    unsigned col = (h - v->cg_line_start) / (v->video_ff[2] ? 4u : 2u);
    if (!g->de || g->vblank || (g->sr & UPD7220_SR_HBLANK) || col >= v->cg_columns)
        col = v->cg_columns - 1u;
    return v->cg_scan[col];
}

uint8_t
pc98_cg_read(const pc98_video_t *v, uint32_t off)
{
    const uint8_t *backup = pc98_cg_backup_byte(v, off);
    if (backup)
        return *backup;

    if (pc98_cg_follows_display(v))
        return pc98_cg_display_byte(v);
    /* A nonzero point in row zero must not expose the overlapping ANK banks. */
    if (!(v->font_addr & 0x7f00u) && (v->font_addr & 0xffu) && pc98_has(v->model, PC98_FEAT_9821_CG))
        return 0;
    return v->font_rom ? v->font_rom[off] : 0xff;
}

void
pc98_cg_write(pc98_video_t *v, uint32_t off, int writable, uint8_t data)
{
    uint8_t *backup = pc98_cg_backup_byte(v, off);
    if (backup) {
        if (*backup != data) {
            *backup = data;
            v->backup_ram_dirty = true;
        }
    } else if (writable && v->font_rom) {
        v->font_rom[off] = data;
    }
}

uint8_t
pc98_cg_window_read(const pc98_video_t *v, uint32_t window_off)
{
    /* JIS98 W/K: the even lane is independent of the display fetch.
     * Leave ANK and the board's battery-backed RAM mapping alone. */
    if (!(window_off & 1u) && (v->font_addr & 0xffu) && pc98_has(v->model, PC98_FEAT_9821_CG)) {
        const unsigned row = (v->font_addr >> 8) & 0x7fu;
        if ((row >= 0x08 && row <= 0x0f) || (row >= 0x59 && row <= 0x5c))
            return 0xff;
        if (row == 0x58 || row >= 0x5d || ((row == 0x56 || row == 0x57) && !v->cg_backup_select))
            return 0xcf;
    }

    const uint32_t off = pc98_cg_window_offset(v, window_off, NULL);
    if (!(v->font_addr & 0x00ffu) && off >= v->font_dump_size)
        return 0xff;
    return pc98_cg_read(v, off);
}

void
pc98_cg_window_write(pc98_video_t *v, uint32_t window_off, uint8_t data)
{
    int writable;
    const uint32_t off = pc98_cg_window_offset(v, window_off, &writable);
    pc98_cg_write(v, off, writable, data);
}
