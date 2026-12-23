/* NEC PC-98 character generator, font ROM and writable glyphs. */

#include <stdlib.h>
#include <string.h>
#include "vid_pc98_core.h"

static void
pc98_font_copy_strip(uint8_t *dst, const uint8_t *dump,
                     unsigned dst_tile, unsigned src_tile,
                     int fill)
{
    /* The 0x46800-byte NEC/T98 FONT.ROM used by the PC-98 MAME sets is not
     * arranged in the same order as the GDC's 16-bit character code.  Treat
     * the file as a sequence of 32-byte tiles (16 left bytes followed by 16
     * right bytes), then place 0x20-tile strips into the native 1 MiB CG
     * address image.  This is the same logical reconstruction used by MAME's
     * init_pc9801_kanji(), but done directly without an intermediate 512 KiB
     * buffer. */
    for (unsigned n = 0; n < 0x20u; n++) {
        size_t d = ((size_t) (dst_tile + n) << 5);
        if (!fill) {
            memset(dst + d, 0, 0x20u);
            continue;
        }

        size_t s = ((size_t) (src_tile + n) << 5);
        for (unsigned line = 0; line < 16u; line++) {
            uint8_t left  = 0;
            uint8_t right = 0;
            if (s + line < PC98_FONT_DUMP_SIZE)
                left = dump[s + line];
            if (s + 16u + line < PC98_FONT_DUMP_SIZE)
                right = dump[s + 16u + line];
            dst[d + line * 2u]      = left;
            dst[d + line * 2u + 1u] = right;
        }
    }
}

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

    /* This exact 0x46800 FONT.ROM (including the common SHA1
     * 554b87377d176830d21bd03964dc71f8e98676b1 dump) is a compact chargen
     * image.  The first 0x1800 bytes are the 8x8 and 8x16 ANK banks and can
     * be consumed directly by our SBCS renderer.  The 16x16 portion is NOT a
     * simple rectangular JIS table: symbols and standard kanji are stored in
     * several strips.  Expanding it as low=01h..5Ch/high=20h..7Fh leaves the
     * actual TVRAM codes (for example xx20h..xx7Fh) at 0xff, which is exactly
     * why every Japanese character rendered as a solid 16x16 rectangle.
     *
     * Reconstruct the native code-indexed 1 MiB image using the strip map
     * used for the real PC-9801 chargen dump. */
    memset(buf, 0xff, PC98_FONT_ADDRESS_SIZE);

    /* FONT.ROM is only the chargen/overlay ROM.  The base JIS CG rows,
     * including symbols, hiragana and katakana, live in four separate
     * 24256C ROMs.  Convert their address-line permutation first, exactly as
     * init_pc9801_kanji() does, then apply the compact FONT.ROM strips below. */
    if (raw_kanji) {
        for (uint32_t tile = 0; tile < PC98_RAW_KANJI_SIZE / 0x20u; tile++) {
            const size_t src = (size_t) pc98_raw_kanji_tile((uint16_t) tile) << 5;
            memcpy(buf + ((size_t) tile << 5), raw_kanji + src, 0x20u);
        }
    }
    memcpy(buf, dump, 0x1800u);

#define COPY_STRIP(d, s) pc98_font_copy_strip(buf, dump, (d), (s), 1)
#define ZERO_STRIP(d)    pc98_font_copy_strip(buf, dump, (d), 0, 0)

    ZERO_STRIP(0x0800);
    ZERO_STRIP(0x0820);
    ZERO_STRIP(0x0840);
    ZERO_STRIP(0x0860);
    ZERO_STRIP(0x0900);
    COPY_STRIP(0x0920, 0x03c0);
    COPY_STRIP(0x0940, 0x03e0);
    COPY_STRIP(0x0960, 0x0400);
    ZERO_STRIP(0x0a00);
    COPY_STRIP(0x0a20, 0x0420);
    COPY_STRIP(0x0a40, 0x0440);
    COPY_STRIP(0x0a60, 0x0460);
    ZERO_STRIP(0x0b00);
    COPY_STRIP(0x0b20, 0x0480);
    COPY_STRIP(0x0b40, 0x04a0);
    COPY_STRIP(0x0b60, 0x04c0);
    ZERO_STRIP(0x0c00);
    COPY_STRIP(0x0c20, 0x04e0);
    COPY_STRIP(0x0c40, 0x0500);
    COPY_STRIP(0x0c60, 0x0520);
    ZERO_STRIP(0x0d00);
    COPY_STRIP(0x0d20, 0x0540);
    COPY_STRIP(0x0d40, 0x0560);
    COPY_STRIP(0x0d60, 0x0580);
    ZERO_STRIP(0x0e00);
    ZERO_STRIP(0x0e20);
    ZERO_STRIP(0x0e40);
    ZERO_STRIP(0x0e60);
    ZERO_STRIP(0x0f00);
    ZERO_STRIP(0x0f20);
    ZERO_STRIP(0x0f40);
    ZERO_STRIP(0x0f60);

    for (unsigned dst_row = 0x1000u, src_row = 0x0660u;
         dst_row < 0x8000u;
         dst_row += 0x0100u, src_row += 0x0060u) {
        ZERO_STRIP(dst_row);
        COPY_STRIP(dst_row + 0x20u, src_row + 0x00u);
        COPY_STRIP(dst_row + 0x40u, src_row + 0x20u);
        COPY_STRIP(dst_row + 0x60u, src_row + 0x40u);
    }

#undef COPY_STRIP
#undef ZERO_STRIP

    if (v->owns_font)
        free(v->font_rom);
    v->font_rom       = buf;
    v->font_dump_size = PC98_FONT_DUMP_SIZE;
    v->owns_font      = 1;
    return 0;
}

int
pc98_video_install_font_dump(pc98_video_t *v, const uint8_t *dump, size_t size)
{
    return pc98_video_install_font_set(v, dump, size, NULL, 0);
}

/*
 * One decoder for both CG windows.
 *
 * The character generator is reachable two ways, and the VX firmware uses
 * both: the A4000h memory window, where the scanline comes from the address
 * bus, and the port pair A5h/A9h, where it comes from the A5h latch.  They
 * must resolve a given latched code to the same byte, because the CG BIOS
 * at FEB73h/FEC51h writes a character through one and reads it back through
 * the other.
 *
 * `line` is the doubled scanline (0, 2, ... 30) as latched from A5h bits
 * 3:0, and `lr` the left/right half from A5h bit 5.  The selection rules,
 * in the order the hardware applies them:
 *
 *   low code byte == 0   an ANK (single-byte) character, whose code is the
 *                        HIGH byte; 8x8 or 8x16 according to FONTSEL.  ROM.
 *   code & 7c00 == 0800  the 8x16 single-byte area.  ROM.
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

    if ((v->font_addr & 0x7c00u) == 0x0800u)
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
 * For line-drawing and special characters (JIS 2Ch-2Fh, A3h = 0Ch-0Fh)
 * and programmable characters, A5h bit 5 selects which half appears at
 * odd addresses.
 */
static uint32_t
pc98_cg_window_offset(const pc98_video_t *v, uint32_t window_off,
                      int *writable)
{
    const uint16_t hi = (uint16_t) (v->font_addr & 0xff00u);
    const uint32_t lr = ((hi & 0x7c00u) == 0x0c00u || hi == 0x5600u || hi == 0x5700u)
        ? (uint32_t) v->font_lr
        : (window_off & 1u);

    return pc98_cg_offset(v, window_off & 0x1eu, lr, writable);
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

uint8_t
pc98_cg_read(const pc98_video_t *v, uint32_t off)
{
    const uint8_t *backup = pc98_cg_backup_byte(v, off);
    if (backup)
        return *backup;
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
