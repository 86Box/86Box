/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Test of the rules in vga_rules against measurements of the VGA
 *          modes of real cards: a Matrox Millennium (MGA-2064W), an ATI
 *          Rage IIC AGP and an ATI Rage 128 Pro. Each card is the SVGA
 *          core with the rules that card has.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/timer.h>
#include <86box/pit.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_svga_render.h>

#include "vid_svga_core_stubs.h"

#define ROW_PIXELS 2048
#define ROWS       1100

enum { MILLENNIUM = 1, RAGE2C = 2, RAGE128 = 4 };

static const struct {
    const char *name;
    int         id;
    uint32_t    rules;
} cards[3] = {
    { "Millennium", MILLENNIUM, VGA_RULES_MILLENNIUM },
    { "Rage IIC", RAGE2C, VGA_RULES_RAGE2C },
    { "Rage 128 Pro", RAGE128, VGA_RULES_RAGE128 }
};

typedef struct bios_mode_t {
    const char *name;
    uint8_t     misc;
    uint8_t     seq[5];
    uint8_t     crtc[25];
    uint8_t     gdc[9];
    uint8_t     attr[5]; /* 10h-14h */
} bios_mode_t;

static const bios_mode_t mode_03 = {
    "03h", 0x67, { 0x03, 0x00, 0x03, 0x00, 0x02 },
    { 0x5f, 0x4f, 0x50, 0x82, 0x55, 0x81, 0xbf, 0x1f, 0x00, 0x4f, 0x0d, 0x0e, 0x00,
      0x00, 0x00, 0x00, 0x9c, 0x8e, 0x8f, 0x28, 0x1f, 0x96, 0xb9, 0xa3, 0xff },
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x0e, 0x00, 0xff }, { 0x0c, 0x00, 0x0f, 0x08, 0x00 }
};
static const bios_mode_t mode_12 = {
    "12h", 0xe3, { 0x03, 0x01, 0x0f, 0x00, 0x06 },
    { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0x0b, 0x3e, 0x00, 0x40, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0xea, 0x8c, 0xdf, 0x28, 0x00, 0xe7, 0x04, 0xe3, 0xff },
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x0f, 0xff }, { 0x01, 0x00, 0x0f, 0x00, 0x00 }
};
static const bios_mode_t mode_13 = {
    "13h", 0x63, { 0x03, 0x01, 0x0f, 0x00, 0x0e },
    { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0xbf, 0x1f, 0x00, 0x41, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x9c, 0x8e, 0x8f, 0x28, 0x40, 0x96, 0xb9, 0xa3, 0xff },
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x05, 0x0f, 0xff }, { 0x41, 0x00, 0x0f, 0x00, 0x00 }
};

static svga_t *svga;
static int     card;
static int     failed;

/* The ports as the cards have them, with the CRTC registers in the card's own code. */
static void
card_out(uint16_t addr, uint8_t val, void *priv)
{
    val &= svga_vga_bits(svga, addr);
    if ((card == MILLENNIUM) && (addr >= 0x3c6) && (addr <= 0x3c9)) {
        tvp3026_ramdac_out(addr, 0, 0, val, svga->ramdac, svga);
        return;
    }
    switch (addr) {
        case 0x3d4:
            svga->crtcreg = val & 0x3f;
            break;
        case 0x3d5:
            if (svga->crtcreg > 0x18)
                break;
            svga->crtc[svga->crtcreg] = val;
            svga_recalctimings(svga);
            break;
        default:
            svga_out(addr, val, priv);
            break;
    }
}

static uint8_t
card_in(uint16_t addr, void *priv)
{
    if (addr == 0x3d5)
        return svga->crtc[svga->crtcreg];
    if ((card == MILLENNIUM) && (addr >= 0x3c6) && (addr <= 0x3c9) && (addr != 0x3c7))
        return tvp3026_ramdac_in(addr, 0, 0, svga->ramdac, svga);
    return svga_in(addr, priv);
}

static void
outp(uint16_t port, uint8_t val)
{
    card_out(port, val, svga);
}

static uint8_t
inp(uint16_t port)
{
    return card_in(port, svga);
}

static void
out_indexed(uint16_t port, uint8_t index, uint8_t val)
{
    outp(port, index);
    outp(port + 1, val);
}

static void
out_attr(uint8_t index, uint8_t val)
{
    inp(0x3da);
    outp(0x3c0, index);
    outp(0x3c0, val);
}

static void
check(int ok, const char *what)
{
    const char *name = "";

    for (int i = 0; i < 3; i++) {
        if (cards[i].id == card)
            name = cards[i].name;
    }
    printf("%s %s: %s\n", ok ? "ok  " : "FAIL", name, what);
    failed += !ok;
}

static void
write_byte(uint32_t addr, uint8_t val)
{
    svga_write(addr, val, svga);
}

static void
set_mode(const bios_mode_t *mode)
{
    outp(0x3c2, mode->misc);
    outp(0x3c6, 0xff);
    for (int i = 0; i < 5; i++)
        out_indexed(0x3c4, i, mode->seq[i]);
    for (int i = 0; i < 25; i++)
        out_indexed(0x3d4, i, mode->crtc[i]);
    for (int i = 0; i < 9; i++)
        out_indexed(0x3ce, i, mode->gdc[i]);
    for (int i = 0; i < 16; i++)
        out_attr(i, i);
    for (int i = 0; i < 5; i++)
        out_attr(0x10 + i, mode->attr[i]);
    outp(0x3c0, 0x20);
    svga_recalctimings(svga);
}

static void
fill_dac(void)
{
    outp(0x3c8, 0x00);
    for (int i = 0; i < 256; i++) {
        outp(0x3c9, i);
        outp(0x3c9, i + 21);
        outp(0x3c9, (i >> 2) ^ 42);
    }
}

/* Runs to the start of the next frame. */
static void
run_frame(void)
{
    do
        svga_poll(svga);
    while (svga->linepos || svga->vc);
}

static void
draw_frame(void)
{
    svga->fullchange = 3;
    run_frame();
}

static uint32_t
pixel(int x, int y)
{
    return video_monitor_pending->target_buffer->line[y + svga->y_add][svga->x_add + x];
}

/* The scan lines of a character row of 16 that have another color than bg at
   dot x, as bits. */
static uint16_t
row_lines(int x, int row, uint8_t bg)
{
    uint16_t lines = 0;

    for (int i = 0; i < 16; i++)
        lines |= (pixel(x, (row * 16) + i) != svga->pallook[bg]) << i;
    return lines;
}

/* Mode 3 with a font of blanks, except for a solid character DBh. */
static void
set_text(void)
{
    set_mode(&mode_12);
    out_indexed(0x3c4, 2, 0x04);
    for (int i = 0; i < 0x2000; i++)
        write_byte(0xa0000 + i, ((i >> 5) == 0xdb) ? 0xff : 0x00);
    set_mode(&mode_03);
}

static void
put_text(int column, int row, uint8_t chr, uint8_t attr)
{
    write_byte(0xb8000 + (row * 160) + (column * 2), chr);
    write_byte(0xb8001 + (row * 160) + (column * 2), attr);
}

/* The display is one character wider than CRTC 1, even or odd. */
static void
test_width(void)
{
    int bad = 0;

    set_mode(&mode_12);
    for (int end = 0x4f; end >= 0x4c; end--) {
        out_indexed(0x3d4, 0x01, end);
        bad += svga->hdisp != ((end + 1) * 8);
    }
    check(!bad, "characters displayed");
}

/* Blanks with these attributes, one in each row of the screen, and the rows that
   had an underline. The Millennium gave all of them, the ATI cards 01h and 81h. */
static void
test_underline(void)
{
    static const uint8_t attrs[12] = { 0x00, 0x01, 0x07, 0x08, 0x09, 0x0f, 0x11, 0x21, 0x41, 0x71, 0x81, 0x89 };
    static const uint8_t lines[3]  = { 0x0f, 0x05, 0x1f };

    set_text();
    out_attr(0x10, 0x04);
    outp(0x3c0, 0x20);
    out_indexed(0x3d4, 0x0a, 0x20);
    for (int i = 0; i < 12; i++) {
        for (int k = 0; k < 80; k++)
            put_text(k, i, ' ', attrs[i]);
    }
    for (int i = 0; i < 3; i++) {
        int bad = 0;

        out_indexed(0x3d4, 0x14, lines[i]);
        run_frame();
        draw_frame();
        for (int row = 0; row < 12; row++) {
            const int under = (row == 1) || (row == 4) || (row == 10) || (row == 11);

            bad += row_lines(18, row, attrs[row] >> 4) != ((under && (lines[i] < 16)) ? (1 << lines[i]) : 0);
        }
        check(!bad, "underline");
    }
}

/* CRTC 0Ah and 0Bh, and the lines the cursor had. */
static void
test_cursor_range(void)
{
    static const struct {
        uint8_t  start;
        uint8_t  end;
        uint16_t lines;
    } shapes[] = {
        { 0x0d, 0x0e, 0x6000 }, { 0x0e, 0x0d, 0x0000 }, { 0x0c, 0x04, 0x0000 }, { 0x00, 0x0f, 0xffff },
        { 0x0f, 0x00, 0x0000 }, { 0x0c, 0x1f, 0xf000 }, { 0x10, 0x1f, 0x0000 }, { 0x1f, 0x05, 0x0000 }
    };
    int bad = 0;

    set_text();
    for (int i = 0; i < 80; i++)
        put_text(i, 0, ' ', 0x07);
    out_indexed(0x3d4, 0x0f, 40);
    for (size_t i = 0; i < sizeof(shapes) / sizeof(shapes[0]); i++) {
        uint16_t lines = 0;

        out_indexed(0x3d4, 0x0a, shapes[i].start);
        out_indexed(0x3d4, 0x0b, shapes[i].end);
        run_frame();
        for (int k = 0; k < 70; k++) {
            draw_frame();
            lines |= row_lines(40 * 9, 0, 0);
        }
        bad += lines != shapes[i].lines;
    }
    check(!bad, "cursor shapes");
}

/* The DAC entry a screen of one byte had in mode 13h, with changes of the
   attribute controller: pairs of index and value. */
static void
test_palette_13(void)
{
    static const struct {
        uint8_t     attrs[10];
        uint8_t     entries[3]; /* for 12h, 33h and C5h */
        const char *what;
    } tests[] = {
        { { 0xff }, { 0x12, 0x33, 0xc5 }, "mode 13h, palette of the BIOS" },
        { { 0x01, 0x06, 0x02, 0x09, 0x03, 0x0a, 0x05, 0x0b, 0x0c, 0x01 }, { 0x69, 0xaa, 0x1b }, "mode 13h, palette changed" },
        { { 0x01, 0x31, 0x02, 0x32, 0x03, 0x33, 0x05, 0x35, 0x0c, 0x3c }, { 0x12, 0x33, 0xc5 }, "mode 13h, palette bits 5 and 4" },
        { { 0x14, 0x0c, 0xff }, { 0x12, 0x33, 0xc5 }, "mode 13h, color select" }
    };
    static const uint8_t fill[3] = { 0x12, 0x33, 0xc5 };

    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        int bad = 0;

        for (int k = 0; k < 3; k++) {
            set_mode(&mode_13);
            for (int addr = 0; addr < 1280; addr++)
                write_byte(0xa0000 + addr, fill[k]);
            for (int n = 0; (n < 10) && (tests[i].attrs[n] != 0xff); n += 2)
                out_attr(tests[i].attrs[n], tests[i].attrs[n + 1]);
            outp(0x3c0, 0x20);
            run_frame();
            draw_frame();
            for (int x = 0; x < 640; x++)
                bad += pixel(x, 0) != svga->pallook[tests[i].entries[k]];
        }
        check(!bad, tests[i].what);
    }
    set_mode(&mode_12);
}

static uint8_t
in_attr(uint8_t index)
{
    inp(0x3da);
    outp(0x3c0, index);
    return inp(0x3c1);
}

/* 3C1h is not written, and the palette is out of reach while the display has it. */
static void
test_palette_access(void)
{
    set_mode(&mode_12);
    inp(0x3da);
    outp(0x3c0, 0x01);
    outp(0x3c1, 0x3e);
    check((in_attr(0x01) == 0x01), "3C1h is read only");
    inp(0x3da);
    outp(0x3c0, 0x21);
    check(inp(0x3c1) == ((card == MILLENNIUM) ? 0x3f : 0x00), "palette read while it is displayed");
    outp(0x3c0, 0x3e);
    outp(0x3c0, 0x02);
    outp(0x3c0, 0x15);
    check((in_attr(0x01) == 0x01) && (in_attr(0x02) == 0x15), "palette write while it is displayed");
    inp(0x3da);
    outp(0x3c0, 0x33);
    outp(0x3c0, 0x05);
    check(in_attr(0x33) == 0x05, "the other registers while it is displayed");
    out_attr(0x13, 0x00);
}

static uint8_t
read_byte(uint32_t addr)
{
    return svga_read(addr, svga);
}

/* Write mode 0 to all planes, sequential, in the A0000-AFFFF window. */
static void
set_planar(void)
{
    static const uint8_t gdc[9] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x0f, 0xff };

    for (int i = 0; i < 9; i++)
        out_indexed(0x3ce, i, gdc[i]);
    out_indexed(0x3c4, 2, 0x0f);
    out_indexed(0x3c4, 4, 0x06);
    outp(0x3c2, 0xe3);
}

/* The offset in the planes that addresses 0 to 3 of each window had, in every
   combination of extended memory (SEQ 4 bit 1), odd/even mode, GC 6 bit 1 and
   the page select (bit 5 of 3C2h), and the latches a read there loads. */
static void
test_window(void)
{
    static const uint32_t windows[5] = { 0xa0000, 0xa0000, 0xb0000, 0xb8000, 0xb0000 };
    int                   writes     = 0;
    int                   reads      = 0;
    int                   latches    = 0;

    set_mode(&mode_12);
    for (int i = 0; i < 5; i++) {
        const int select = i & 3; /* the last is the upper half of the first */

        for (int k = 0; k < 16; k++) {
            for (int a = 0; a < 4; a++) {
                const int replace = k & 4;
                int       offset  = a;
                int       found   = -1;
                int       plane;

                if (replace && !select)
                    offset = (a & ~1) | (i == 4);
                else if (replace)
                    offset = (a & ~1) | !(k & 8);
                /* Write one byte, and look for it. */
                for (int pass = 0; pass < 2; pass++) {
                    set_planar();
                    for (int n = 0; n < 4; n++) {
                        for (int p = 0; p < 4; p++) {
                            out_indexed(0x3c4, 2, 1 << p);
                            write_byte(0xa0000 + n, pass ? ((p << 4) | n | 0x80) : 0x00);
                        }
                    }
                    out_indexed(0x3c4, 2, 0x0f);
                    out_indexed(0x3c4, 4, ((k & 1) ? 0x02 : 0x00) | ((k & 2) ? 0x04 : 0x00));
                    out_indexed(0x3ce, 5, (k & 2) ? 0x00 : 0x10);
                    out_indexed(0x3ce, 6, 0x01 | (select << 2) | (replace ? 0x02 : 0x00));
                    outp(0x3c2, (k & 8) ? 0xe3 : 0xc3);
                    out_indexed(0x3ce, 4, 2);
                    plane = (k & 2) ? 2 : (2 | (a & 1));
                    if (pass) {
                        reads += read_byte(windows[i] + a) != ((plane << 4) | offset | 0x80);
                        for (int p = 0; p < 4; p++)
                            latches += svga->latch.b[p] != ((p << 4) | offset | 0x80);
                    } else {
                        write_byte(windows[i] + a, 0x5a);
                        set_planar();
                        out_indexed(0x3ce, 4, plane);
                        for (int n = 0; n < 4; n++) {
                            if (read_byte(0xa0000 + n) == 0x5a)
                                found = (found == -1) ? n : 4;
                        }
                        writes += found != offset;
                    }
                }
            }
        }
    }
    check(!writes, "offsets written in the windows");
    check(!reads, "offsets read in the windows");
    check(!latches, "latches loaded from the offset of the data");
    set_mode(&mode_12);
}

/* Chain-4: the offsets in the planes of addresses in the window, and the picture,
   which shows the bytes in the order of their addresses. */
static void
test_chain4(void)
{
    static const struct {
        uint8_t  gdc6;
        uint32_t addr;
        uint16_t offset;
    } cases[] = {
        { 0x05, 0xa0000, 0x0000 }, { 0x05, 0xa0005, 0x0004 }, { 0x05, 0xa4001, 0x4001 }, { 0x05, 0xa8002, 0x8002 }, { 0x05, 0xac007, 0xc007 },
        { 0x01, 0xa0005, 0x0004 }, { 0x01, 0xac005, 0xc007 }, { 0x01, 0xb0006, 0x0004 }, { 0x01, 0xbc003, 0xc003 }, { 0x03, 0xbc006, 0xc007 }
    };
    int bad = 0;

    if (!(svga->vga_rules & VGA_RULE_CHAIN4))
        return;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        set_mode(&mode_13);
        out_indexed(0x3ce, 6, cases[i].gdc6);
        write_byte(cases[i].addr, 0xa5);
        bad += read_byte(cases[i].addr) != 0xa5;
        set_planar();
        out_indexed(0x3ce, 4, cases[i].addr & 3);
        bad += read_byte(0xa0000 + cases[i].offset) != 0xa5;
        write_byte(0xa0000 + cases[i].offset, 0x00);
    }
    check(!bad, "chain-4 offsets");

    bad = 0;
    set_mode(&mode_13);
    for (int i = 0; i < 0x10000; i++)
        write_byte(0xa0000 + i, (i * 7) ^ (i >> 8));
    run_frame();
    draw_frame();
    for (int y = 0; y < 200; y += 3) {
        for (int x = 0; x < 320; x++) {
            const int i = (y * 320) + x;

            bad += pixel(x * 2, y * 2) != svga->pallook[((i * 7) ^ (i >> 8)) & 0xff];
        }
    }
    check(!bad, "mode 13h picture");
    set_mode(&mode_12);
}

/* The Millennium's chain-4: address, GC 6, SEQ 4, and the offset in the planes. */
static void
test_chain4_64k(void)
{
    static const struct {
        uint32_t addr;
        uint8_t  gdc6;
        uint8_t  seq4;
        uint16_t offset;
    } cases[] = {
        { 0xa0005, 0x05, 0x0e, 0x0004 }, { 0xa4001, 0x05, 0x0e, 0x4000 }, { 0xac006, 0x05, 0x0e, 0xc004 }, { 0xa4001, 0x05, 0x0c, 0x0000 },
        { 0xac006, 0x05, 0x0c, 0x0004 }, { 0xac005, 0x01, 0x0e, 0xc004 }, { 0xb0002, 0x01, 0x0e, 0x0000 }, { 0xbc007, 0x03, 0x0e, 0xc004 }
    };
    int bad = 0;

    if (!(svga->vga_rules & VGA_RULE_CHAIN4_64K))
        return;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        set_mode(&mode_13);
        out_indexed(0x3ce, 6, cases[i].gdc6);
        out_indexed(0x3c4, 4, cases[i].seq4);
        write_byte(cases[i].addr, 0xa5);
        bad += read_byte(cases[i].addr) != 0xa5;
        set_planar();
        out_indexed(0x3ce, 4, cases[i].addr & 3);
        bad += read_byte(0xa0000 + cases[i].offset) != 0xa5;
        write_byte(0xa0000 + cases[i].offset, 0x00);
    }
    check(!bad, "chain-4 offsets");
    set_mode(&mode_12);
}

/* The bits of the registers that can be changed, and the indexes. */
static void
test_register_bits(void)
{
    static const uint8_t seq[3]      = { 0x0f, 0x3f, 0x0e };
    static const uint8_t gdc[9]      = { 0x0f, 0x0f, 0x0f, 0x1f, 0x03, 0x7b, 0x0f, 0x0f, 0xff };
    static const uint8_t crtc[9][2]  = { { 0x08, 0x7f }, { 0x0a, 0x3f }, { 0x0b, 0x7f }, { 0x0c, 0xff }, { 0x0d, 0xff },
                                         { 0x0e, 0xff }, { 0x0f, 0xff }, { 0x13, 0xff }, { 0x14, 0x7f } };
    static const uint8_t attr[5]     = { 0xef, 0xff, 0x3f, 0x0f, 0x0f };
    static const uint8_t latches[4]  = { 0xff, 0x00, 0x00, 0x00 };
    int                  bad         = 0;

    set_mode(&mode_12);
    for (int i = 0; i < 3; i++) {
        out_indexed(0x3c4, i + 2, 0xff);
        bad += inp(0x3c5) != seq[i];
    }
    for (int i = 0; i < 9; i++) {
        out_indexed(0x3ce, i, 0xff);
        bad += inp(0x3cf) != gdc[i];
    }
    for (int i = 0; i < 9; i++) {
        out_indexed(0x3d4, crtc[i][0], 0xff);
        bad += inp(0x3d5) != crtc[i][1];
    }
    for (int i = 0; i < 0x15; i++) {
        out_attr(i, 0xff);
        bad += in_attr(i) != ((i < 0x10) ? 0x3f : attr[i - 0x10]);
    }
    check(!bad, "register bits");

    set_mode(&mode_12);
    write_byte(0xa0005, 0x55);
    read_byte(0xa0005);
    bad = 0;
    for (int i = 0; i < 4; i++) {
        outp(0x3ce, 0xf8 + i);
        bad += inp(0x3cf) != latches[i];
    }
    outp(0x3ce, 0xff);
    bad += inp(0x3ce) != 0x0f;
    outp(0x3c4, 0xff);
    bad += inp(0x3c4) != 0x07;
    check(!bad, "register indexes");
}

/* The vertical retrace flag of 3DAh, in lines from the end of the display: when it
   was set and for how long. 3DAh bit 0 is clear in the lines displayed, and only in
   those. The Rage 128 Pro has its own code for the retrace flag. */
static void
test_status(void)
{
    static const struct {
        const bios_mode_t *mode;
        double             start[2]; /* Millennium, Rage IIC */
        double             length[2];
    } tests[] = { { &mode_03, { 13.04, 7.00 }, { 2.02, 16.00 } }, { &mode_12, { 11.02, 8.02 }, { 2.01, 16.00 } },
                  { &mode_13, { 13.04, 7.04 }, { 2.01, 16.00 } } };

    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        const int n    = (card == MILLENNIUM) ? 0 : 1;
        double    now  = 0.0;
        double    end  = 0.0;
        double    rise = 0.0;
        double    fall = 0.0;
        int       bad  = 0;
        uint8_t   old;

        set_mode(tests[i].mode);
        run_frame();
        run_frame();
        const double line = (double) svga->dispontime + (double) svga->dispofftime;

        old = svga->cgastat;
        do {
            if (!svga->linepos)
                bad += !(svga->cgastat & 1) != (svga->vc < svga->dispend);
            svga_poll(svga);
            if (!(old & 1) && (svga->cgastat & 1))
                end = now;
            if (!(old & 8) && (svga->cgastat & 8))
                rise = now;
            if ((old & 8) && !(svga->cgastat & 8))
                fall = now;
            old = svga->cgastat;
            now += svga->linepos ? (double) svga->dispofftime : (double) svga->dispontime;
        } while (svga->linepos || svga->vc);
        check(!bad, "display flag in step with the picture");
        if (card == RAGE128)
            continue;
        check(fabs(((rise - end) / line) - tests[i].start[n]) < 0.1, "start of the retrace flag");
        check(fabs(((fall - rise) / line) - tests[i].length[n]) < 0.1, "length of the retrace flag");
    }
}

/* Sequences of accesses to the DAC, in the order they were made on the cards, and
   the bytes they gave. Rnn writes the read index, Wnn the write index and Dnn the
   data port; rn reads n bytes of data, s reads the state and the write index, and F
   fills the DAC again. The Rage 128 Pro has its own code. */
static void
test_dac(void)
{
    static const struct {
        const char *ops;
        const char *bytes[2]; /* Millennium, Rage IIC */
    } tests[] = {
        { "R10 s r1 s r2 s r3 s",
          { "0311100311252e031211262e0313", "0311100311252e031211262e0313" } },
        { "R10 W40 s r9 s",
          { "004000153a01163a02173a0043", "00401010101010101010100040" } },
        { "R10 r3 W40 s r9 s",
          { "10252e004000153a01163a02173a0043", "10252e00401111111111111111110040" } },
        { "R10 r1 W40 r9 s",
          { "1000153a01163a02173a0043", "102525252525252525250040" } },
        { "R10 W40 D2a r8 s",
          { "153a01163a02173a0043", "10101010101010100040" } },
        { "F W40 D01 D02 R40 r6 s",
          { "01023a01163a0343", "00153a01163a0343" } },
        { "F W10 r9 s",
          { "10252e11262e12272e0013", "0202020202020202020010" } },
        { "Rff r6 s",
          { "3f141500152a0302", "3f141500152a0302" } },
        { "R10 D01 D02 D03 s R0e r9 r6",
          { "03120e23290f242901020311262e12272e", "03110e23290f242910252e11262e12272e" } },
        { "F R10 r3 D01 D02 D03 s R0e r9 r9",
          { "10252e03130e23290f242910252e01020312272e13282e", "10252e03120e23290f242910252e11262e12272e13282e" } },
        { "F W20 Dff Dff Dff R20 r3",
          { "3f3f3f", "3f3f3f" } }
    };
    const int column = card >> 1;

    if (column >= (int) (sizeof(tests[0].bytes) / sizeof(tests[0].bytes[0])))
        return;
    fill_dac();
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        char got[64] = "";
        int  n       = 0;

        for (const char *op = tests[i].ops; *op; op++) {
            const int val = (int) strtol(op + 1, NULL, 16);

            switch (*op) {
                case 'R':
                    outp(0x3c7, val);
                    op += 2;
                    break;
                case 'W':
                    outp(0x3c8, val);
                    op += 2;
                    break;
                case 'D':
                    outp(0x3c9, val);
                    op += 2;
                    break;
                case 'r':
                    for (int k = 0; k < val; k++)
                        n += snprintf(got + n, sizeof(got) - n, "%02x", inp(0x3c9));
                    op++;
                    break;
                case 's':
                    n += snprintf(got + n, sizeof(got) - n, "%02x", inp(0x3c7));
                    n += snprintf(got + n, sizeof(got) - n, "%02x", inp(0x3c8));
                    break;
                case 'F':
                    fill_dac();
                    break;
                default:
                    break;
            }
        }
        check(!strcmp(got, tests[i].bytes[column]), tests[i].ops);
    }
    fill_dac();
}

/* Frames the cursor and a blinking character were shown for, and not. */
static void
test_blink(void)
{
    if (card != MILLENNIUM)
        return;
    set_text();
    put_text(0, 0, 0xdb, 0x84);
    for (int i = 1; i < 80; i++)
        put_text(i, 0, ' ', 0x07);
    out_indexed(0x3d4, 0x0a, 0x00);
    out_indexed(0x3d4, 0x0f, 40);
    for (int skew = 0; skew < 3; skew++) {
        int bad    = 0;
        int old[2] = { -1, -1 };
        int since[2] = { 0, 0 };

        out_indexed(0x3d4, 0x0b, (skew << 5) | 0x0f);
        run_frame();
        for (int k = 0; k < 200; k++) {
            int now[2];

            draw_frame();
            now[0] = row_lines((40 + skew) * 9, 0, 0) != 0;
            now[1] = row_lines(0, 0, 0) != 0;
            for (int i = 0; i < 2; i++) {
                if (now[i] == old[i]) {
                    since[i]++;
                    bad += since[i] > (16 << i);
                    continue;
                }
                bad += (old[i] >= 0) && (k > 64) && (since[i] != (16 << i));
                old[i]   = now[i];
                since[i] = 1;
            }
        }
        check(!bad, "cursor and character blinking");
    }
}

/* A start address written in the vertical blank, and one in the picture. The lower
   half of the memory has color 1, and the upper half color 4. */
static void
test_start_address(void)
{
    if (!(svga->vga_rules & VGA_RULE_START_TOP))
        return;
    for (int i = 0; i < 2; i++) {
        uint32_t color[2];

        set_mode(&mode_12);
        out_indexed(0x3ce, 1, 0x0f);
        for (uint32_t addr = 0; addr < 0x10000; addr++) {
            if (!(addr & 0x7fff))
                out_indexed(0x3ce, 0, addr ? 4 : 1);
            write_byte(0xa0000 + addr, 0x00);
        }
        run_frame();
        while (svga->vc != (i ? 2 : 520))
            svga_poll(svga);
        out_indexed(0x3d4, 0x0c, 0x80);
        for (int k = 0; k < 2; k++) {
            draw_frame();
            color[k] = pixel(0, 100);
        }
        /* The first call only ran to the end of the vertical blank, or of the picture. */
        check((color[1] == svga->pallook[4]) && (!i || (color[0] == svga->pallook[1])),
              i ? "start address written in the picture" : "start address written in the vertical blank");
    }
    set_mode(&mode_12);
}

/* The rows of the picture in the lines around a split, with lines doubled by CRTC
   9 bit 7. Row 0 is in two lines again, whether the split is at an even line or not. */
static void
test_split(void)
{
    int bad = 0;

    if (!(svga->vga_rules & VGA_RULE_SPLIT))
        return;
    set_mode(&mode_12);
    out_indexed(0x3ce, 1, 0x0f);
    for (int addr = 0; addr < (240 * 80); addr++) {
        out_indexed(0x3ce, 0, ((addr / 80) % 15) + 1);
        write_byte(0xa0000 + addr, 0x00);
    }
    out_indexed(0x3d4, 0x07, 0x2e);
    out_indexed(0x3d4, 0x09, 0x80);
    for (int split = 100; split < 106; split++) {
        out_indexed(0x3d4, 0x18, split);
        run_frame();
        draw_frame();
        for (int y = 0; y < 140; y++) {
            const int row = (y <= split) ? (y / 2) : ((y - split - 1) / 2);

            bad += pixel(0, y) != svga->pallook[(row % 15) + 1];
        }
    }
    check(!bad, "split, doubled scan lines");
    set_mode(&mode_12);
}

int
main(void)
{
    static bitmap_t       bitmap;
    static const device_t info = { .name = "SVGA card" };
    static uint32_t       table_6to8[256];

    VGACONST1  = (uint64_t) ((cpuclock / 25175000.0) * (double) (1ULL << 32));
    VGACONST2  = (uint64_t) ((cpuclock / 28322000.0) * (double) (1ULL << 32));
    bitmap.dat = calloc((ROWS + 1) * ROW_PIXELS, sizeof(uint32_t));
    if (!bitmap.dat)
        return 2;
    bitmap.w = ROW_PIXELS;
    bitmap.h = ROWS;
    for (int i = 0; i < ROWS; i++)
        bitmap.line[i] = bitmap.dat + ((i + 1) * ROW_PIXELS);
    for (int i = 0; i < 256; i++)
        table_6to8[i] = ((i & 0x3f) << 2) | ((i & 0x3f) >> 4);
    video_6to8 = table_6to8;
    video_monitor_pending->target_buffer = &bitmap;

    for (int i = 0; i < 3; i++) {
        svga = calloc(1, sizeof(svga_t));
        if (!svga)
            return 2;
        card = cards[i].id;
        svga_init(&info, svga, svga, 1 << 20, NULL, card_in, card_out, NULL, NULL);
        svga->bpp       = 8;
        svga->vga_rules = cards[i].rules;
        svga->ramdac    = tvp3026_ramdac_device.init(&tvp3026_ramdac_device);
        fill_dac();
        test_width();
        test_underline();
        test_cursor_range();
        test_palette_13();
        test_palette_access();
        test_window();
        test_chain4();
        test_chain4_64k();
        test_register_bits();
        test_status();
        test_dac();
        test_blink();
        test_start_address();
        test_split();
    }

    printf("%s\n", failed ? "FAILED" : "All card checks passed.");
    return failed != 0;
}
