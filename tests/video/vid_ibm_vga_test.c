/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Test of the IBM VGA against measurements of the onboard VGA of
 *          an IBM PS/2 Model 30 286. The card is programmed through its
 *          ports with the register values of the BIOS modes, and run with
 *          svga_poll().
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
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/timer.h>
#include <86box/pit.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_svga_render.h>
#include <86box/vid_vga.h>

#define ROW_PIXELS 2048
#define ROWS       1100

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
static const bios_mode_t mode_10 = {
    "10h", 0xa3, { 0x03, 0x01, 0x0f, 0x00, 0x06 },
    { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0xbf, 0x1f, 0x00, 0x40, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x83, 0x85, 0x5d, 0x28, 0x0f, 0x63, 0xba, 0xe3, 0xff },
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x0f, 0xff }, { 0x01, 0x00, 0x0f, 0x00, 0x00 }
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

static vga_t  *vga;
static svga_t *svga;
static int     failed;

/* Used by vid_vga.c, beyond what the shared stubs have. */
void
video_inform_card(video_timing_t *timing, const video_timings_t *table, int flags, monitor_t *monitor)
{
    (void) timing;
    (void) table;
    (void) flags;
    (void) monitor;
}
int
rom_init(rom_t *rom, const char *fn, uint32_t address, int size, int mask, int file_offset, uint32_t flags)
{
    (void) rom;
    (void) fn;
    (void) address;
    (void) size;
    (void) mask;
    (void) file_offset;
    (void) flags;
    return 0;
}
int
rom_present(const char *fn)
{
    (void) fn;
    return 0;
}
const char *
machine_get_internal_name(void)
{
    return "ibmps2_m30_286";
}

extern void *ps1vga_init(const device_t *info);

static void
outp(uint16_t port, uint8_t val)
{
    vga_out(port, val, vga);
}

static uint8_t
inp(uint16_t port)
{
    return vga_in(port, vga);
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
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    failed += !ok;
}

static void
check_near(double got, double want, double within, const char *mode, const char *what)
{
    const int ok = fabs(got - want) <= within;

    printf("%s mode %s, %s: %.2f, expected %.2f\n", ok ? "ok  " : "FAIL", mode, what, got, want);
    failed += !ok;
}

static void
set_mode(const bios_mode_t *mode)
{
    outp(0x3c2, mode->misc);
    for (int i = 0; i < 5; i++)
        out_indexed(0x3c4, i, mode->seq[i]);
    out_indexed(0x3d4, 0x11, 0x00);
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

/* Runs to the start of the next frame. */
static void
run_frame(void)
{
    do
        svga_poll(svga);
    while (svga->linepos || svga->vc);
}

/* The vertical retrace flag of 3DAh, in scan lines. */
static void
test_retrace_flag(const bios_mode_t *mode, int crtc11, double start, double length)
{
    const double line  = (double) svga->dispontime + (double) svga->dispofftime;
    double       now   = 0.0;
    double       end   = 0.0; /* of the display time */
    double       rise  = 0.0;
    double       fall  = 0.0;
    uint8_t      old;

    if (crtc11 >= 0)
        out_indexed(0x3d4, 0x11, crtc11);
    run_frame();
    run_frame();
    old = svga->cgastat;
    do {
        /* The interval that ends with this call. */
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

    check_near((rise - end) / line, start, 0.1, mode->name, "lines from the end of the display to the retrace flag");
    check_near((fall - rise) / line, length, 0.1, mode->name, "lines the retrace flag is set");
}

static void
test_retrace(void)
{
    static const struct {
        const bios_mode_t *mode;
        double             start;
    } modes[] = { { &mode_03, 13.03 }, { &mode_10, 38.02 }, { &mode_12, 11.02 }, { &mode_13, 13.03 } };

    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        set_mode(modes[i].mode);
        test_retrace_flag(modes[i].mode, -1, modes[i].start, 2.0);
    }
    /* Only the low four bits are compared: equal ones match 16 lines later.
       Not measured, but what the register is documented to do. */
    set_mode(&mode_12);
    test_retrace_flag(&mode_12, 0x8a, 11.02, 16.0);
    test_retrace_flag(&mode_12, 0x89, 11.02, 15.0);
}

/* The display is one character wider than CRTC 1, even or odd. */
static void
test_display_width(void)
{
    set_mode(&mode_12);
    out_indexed(0x3d4, 0x11, 0x0c);
    for (int end = 0x4f; end >= 0x4c; end--) {
        const double line = (double) svga->dispontime + (double) svga->dispofftime;

        out_indexed(0x3d4, 0x01, end);
        check_near(svga->hdisp / 8.0, end + 1, 0.0, mode_12.name, "characters displayed");
        check_near(100.0 * (double) svga->dispontime / line, end + 1, 0.01, mode_12.name, "characters of the line with the display enabled");
    }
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

/* Sequences of accesses to the DAC, in the order they were made on the PS/2,
   and the bytes it gave. Rnn writes the read index, Wnn the write index and
   Dnn the data port; rn reads n bytes of data, s reads the state and the
   write index, and F fills the DAC again. */
static void
test_dac(void)
{
    static const struct {
        const char *ops;
        uint8_t     ibm[24];
    } tests[] = {
        { "R10 s r1 s r2 s r3 s",
          { 0x03, 0x11, 0x10, 0x03, 0x11, 0x25, 0x2e, 0x03, 0x12, 0x11, 0x26, 0x2e, 0x03, 0x13 } },
        { "R10 W40 s r9 s",
          { 0x00, 0x40, 0x10, 0x25, 0x2e, 0x00, 0x15, 0x3a, 0x01, 0x16, 0x3a, 0x00, 0x43 } },
        { "R10 r3 W40 s r9 s",
          { 0x10, 0x25, 0x2e, 0x00, 0x40, 0x11, 0x26, 0x2e, 0x00, 0x15, 0x3a, 0x01, 0x16, 0x3a, 0x00, 0x43 } },
        { "R10 r1 W40 r9 s",
          { 0x10, 0x25, 0x2e, 0x00, 0x15, 0x3a, 0x01, 0x16, 0x3a, 0x02, 0x00, 0x43 } },
        { "R10 W40 D2a r8 s",
          { 0x10, 0x25, 0x2e, 0x00, 0x15, 0x3a, 0x01, 0x16, 0x00, 0x42 } },
        { "F W40 D01 D02 R40 r6 s",
          { 0x00, 0x15, 0x3a, 0x01, 0x16, 0x3a, 0x03, 0x43 } },
        { "F W10 r9 s",
          { 0x02, 0x17, 0x3a, 0x10, 0x25, 0x2e, 0x11, 0x26, 0x2e, 0x00, 0x13 } },
        { "Rff r6 s",
          { 0x3f, 0x14, 0x15, 0x00, 0x15, 0x2a, 0x03, 0x02 } },
        { "R10 D01 D02 D03 s R0e r9 r6",
          { 0x03, 0x12, 0x0e, 0x23, 0x29, 0x0f, 0x24, 0x29, 0x10, 0x25, 0x2e, 0x01, 0x02, 0x03, 0x12, 0x27, 0x2e } },
        { "F R10 r3 D01 D02 D03 s R0e r9 r9",
          { 0x10, 0x25, 0x2e, 0x03, 0x13, 0x0e, 0x23, 0x29, 0x0f, 0x24, 0x29, 0x10, 0x25, 0x2e, 0x11, 0x26, 0x2e, 0x01, 0x02, 0x03, 0x13, 0x28, 0x2e } }
    };

    fill_dac();
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        uint8_t got[24] = { 0 };
        int     n       = 0;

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
                        got[n++] = inp(0x3c9);
                    op++;
                    break;
                case 's':
                    got[n++] = inp(0x3c7);
                    got[n++] = inp(0x3c8);
                    break;
                case 'F':
                    fill_dac();
                    break;
                default:
                    break;
            }
        }
        check(!memcmp(got, tests[i].ibm, sizeof(got)), tests[i].ops);
    }
}

/* Loads the latches of planes 0 to 3 with 15h, 25h, 35h and 45h. */
static void
load_latches(void)
{
    set_mode(&mode_12);
    for (int plane = 0; plane < 4; plane++) {
        out_indexed(0x3c4, 2, 1 << plane);
        svga_write(0xa0005, 0x15 + (plane << 4), svga);
    }
    svga_read(0xa0005, svga);
}

/* CRTC 22h is the latches and 24h the attribute controller's index and
   flip-flop. */
static void
test_undocumented(void)
{
    static const uint8_t latch[3][4] = {
        { 0x15, 0x25, 0x35, 0x45 }, /* sequential */
        { 0x25, 0x25, 0x45, 0x45 }, /* odd/even */
        { 0x25, 0x25, 0x25, 0x25 }  /* chain-4 */
    };
    static const uint8_t flipflop[] = { 0x10, 0x92, 0x0f, 0x92, 0x12, 0x92, 0x12, 0x90, 0x34, 0x10, 0x90, 0x10 };
    uint8_t              got[12];
    int                  n  = 0;
    int                  ok = 1;

    load_latches();
    for (int i = 0; i < 3; i++) {
        out_indexed(0x3ce, 5, (i == 1) ? 0x10 : 0x00);
        out_indexed(0x3c4, 4, (i == 2) ? 0x0e : 0x06);
        for (int plane = 0; plane < 4; plane++) {
            out_indexed(0x3ce, 4, plane);
            outp(0x3d4, 0x22);
            ok &= inp(0x3d5) == latch[i][plane];
        }
    }
    check(ok, "CRTC 22h reads the latches");

    /* Graphics controller F8h to FBh do not. */
    outp(0x3ce, 0xf8);
    ok = inp(0x3cf) == 0xff;
    for (int i = 9; i < 12; i++) {
        outp(0x3ce, 0xf0 | i);
        ok &= inp(0x3cf) != (0x15 + ((i - 8) << 4));
    }
    check(ok, "graphics controller F8h to FBh are 8 to Bh");

    set_mode(&mode_12);
    outp(0x3d4, 0x24);
    inp(0x3da);
    got[n++] = inp(0x3d5);
    outp(0x3c0, 0x12);
    got[n++] = inp(0x3d5);
    got[n++] = inp(0x3c1);
    got[n++] = inp(0x3d5);
    got[n++] = inp(0x3c0);
    got[n++] = inp(0x3d5);
    outp(0x3c0, 0x0f);
    got[n++] = inp(0x3d5);
    outp(0x3c0, 0x34);
    got[n++] = inp(0x3d5);
    got[n++] = inp(0x3c0);
    outp(0x3c0, 0x00);
    got[n++] = inp(0x3d5);
    outp(0x3c0, 0x20);
    got[n++] = inp(0x3d5);
    inp(0x3da);
    got[n++] = inp(0x3d5);
    check(!memcmp(got, flipflop, sizeof(flipflop)), "CRTC 24h reads the attribute index and flip-flop");
}

int
main(void)
{
    static bitmap_t       bitmap;
    static const device_t info = { .name = "IBM VGA" };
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

    vga  = ps1vga_init(&info);
    svga = &vga->svga;

    test_retrace();
    test_display_width();
    test_dac();
    test_undocumented();

    printf("%s\n", failed ? "FAILED" : "All IBM VGA checks passed.");
    return failed != 0;
}
