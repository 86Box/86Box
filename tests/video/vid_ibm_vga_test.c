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
#include <86box/pic.h>
#include <86box/rom.h>
#include <86box/timer.h>
#include <86box/pit.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_svga_render.h>
#include <86box/vid_vga.h>

#include "vid_svga_core_stubs.h"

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
static const char *machine_name = "ibmps2_m30_286";

const char *
machine_get_internal_name(void)
{
    return machine_name;
}

static int irq_requests;

void
picint_common(uint16_t num, int level, int set, uint8_t *irq_state)
{
    if ((num != (1 << 2)) || level || !set || irq_state)
        abort();
    irq_requests++;
}

extern void *ps1vga_init(const device_t *info);

static void
outp(uint16_t port, uint8_t val)
{
    stub_outb(port, val);
}

static uint8_t
inp(uint16_t port)
{
    return stub_inb(port);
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
    outp(0x3c6, 0xff);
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

/* 3DAh bit 0 is clear in the lines that are displayed, and only in those. The
   retrace flag and the interrupt are that far from the first of them. */
static void
test_display_flag(void)
{
    static const bios_mode_t *const modes[2] = { &mode_03, &mode_12 };
    static const double             rise[2]  = { 412.8, 490.8 };
    static const double             irq[2]   = { 399.2, 479.2 };

    for (int i = 0; i < 2; i++) {
        int    bad     = 0;
        double flag    = -1.0;
        double request = -1.0;

        set_mode(modes[i]);
        run_frame();
        out_indexed(0x3d4, 0x11, (modes[i]->crtc[0x11] & 0x4f) | 0x20);
        out_indexed(0x3d4, 0x11, (modes[i]->crtc[0x11] & 0x4f) | 0x10);
        do {
            const uint8_t old = svga->cgastat;

            bad += !(svga->cgastat & 1) != (svga->vc < svga->dispend);
            if ((request < 0.0) && (inp(0x3c2) & 0x80))
                request = svga->vc;
            svga_poll(svga);
            bad += !(svga->cgastat & 1);
            if (!(old & 8) && (svga->cgastat & 8))
                flag = svga->vc + 0.8;
            svga_poll(svga);
        } while (svga->vc);
        check(!bad, "display flag in step with the picture");
        check_near(flag, rise[i], 0.1, modes[i]->name, "line the retrace flag rises in");
        check_near(request, irq[i], 0.5, modes[i]->name, "line the interrupt is requested in");
        out_indexed(0x3d4, 0x11, 0x0e);
    }
    irq_requests = 0;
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

static void
write_byte(uint32_t addr, uint8_t val)
{
    svga_write(addr, val, svga);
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
}

static void
select_page(int bit5)
{
    outp(0x3c2, (inp(0x3cc) & ~0x20) | (bit5 ? 0x20 : 0x00));
}

/* Compares bytes read with those the PS/2 gave, in hexadecimal. */
static void
check_bytes(const uint8_t *got, size_t len, const char *ibm, const char *what)
{
    int bad = strlen(ibm) != (len * 2);

    for (size_t i = 0; !bad && (i < len); i++) {
        char hex[3];

        snprintf(hex, sizeof(hex), "%02x", got[i]);
        if (memcmp(hex, &ibm[i * 2], 2)) {
            printf("     byte %u is %s, IBM %.2s\n", (unsigned) i, hex, &ibm[i * 2]);
            bad = 1;
        }
    }
    check(!bad, what);
}

/* A byte read, the latches as CRTC 22h gives them for each read map, and the
   byte read with map 2 selected. */
static uint8_t *
read_latched(uint8_t *p, uint32_t window, int offset)
{
    out_indexed(0x3ce, 4, 0);
    read_byte(window + 12);
    *p++ = read_byte(window + offset);
    for (int map = 0; map < 4; map++) {
        out_indexed(0x3ce, 4, map);
        outp(0x3d4, 0x22);
        *p++ = inp(0x3d5);
    }
    out_indexed(0x3ce, 4, 2);
    *p++ = read_byte(window + offset);
    out_indexed(0x3ce, 4, 0);
    return p;
}

/* Where odd/even and sequential accesses go, in windows other than the
   128 KB one: graphics controller 6 bit 1 and not odd/even mode replaces A0,
   and the latches are loaded from the same place as the data. */
static void
test_odd_even(void)
{
    static const char *const reads =
        "1010203040301111213141311212223242321313233343331020204040302121"
        "2141414112222242423223232343434311112131413111112131413113132333"
        "4333131323334333112121414131212121414141132323434333232323434343"
        "1010203040301111213141311212223242321313233343331020204040302121"
        "2141414112222242423223232343434310102030403010102030403012122232"
        "4232121222324232102020404030202020404040122222424232222222424242";
    static const char *const text =
        "1121214141312121214141411323234343332323234343431020204040302020"
        "20404040122222424232222222424242";
    static const char *const copies =
        "10203040102030401222324212223242";
    static const char *const writes =
        "1100330000220044110033000022004411003300002200441100330000220044"
        "1122334411223344112233441122334411223344112233441122334411223344"
        "1100330022004400110033002200440000110033002200440011003300220044"
        "2200440022004400220044002200440000220044002200440022004400220044"
        "1100330000220044110033000022004411003300002200441100330000220044"
        "1122334411223344112233441122334411223344112233441122334411223344"
        "1100330022004400110033002200440011003300220044001100330022004400"
        "2200440022004400220044002200440022004400220044002200440022004400";
    uint8_t  got[256];
    uint8_t *p = got;

    /* Each byte has its plane plus one and its offset. */
    set_mode(&mode_12);
    set_planar();
    for (int plane = 0; plane < 4; plane++) {
        out_indexed(0x3c4, 2, 1 << plane);
        for (int i = 0; i < 16; i++)
            write_byte(0xa0000 + i, ((plane + 1) << 4) | i);
    }
    out_indexed(0x3c4, 2, 0x0f);

    for (int i = 0; i < 8; i++) {
        out_indexed(0x3ce, 5, (i & 1) ? 0x10 : 0x00);
        out_indexed(0x3ce, 6, 0x05 | (i & 2));
        out_indexed(0x3c4, 4, (i & 1) ? 0x02 : 0x06);
        select_page(i & 4);
        for (int offset = 0; offset < 4; offset++)
            p = read_latched(p, 0xa0000, offset);
    }
    check_bytes(got, p - got, reads, "reads and latches at A0000");

    p = got;
    out_indexed(0x3ce, 5, 0x10);
    out_indexed(0x3ce, 6, 0x0e);
    out_indexed(0x3c4, 4, 0x02);
    for (int i = 0; i < 2; i++) {
        select_page(i);
        for (int offset = 0; offset < 4; offset++)
            p = read_latched(p, 0xb8000, offset);
    }
    check_bytes(got, p - got, text, "reads and latches at B8000");

    p = got;
    select_page(1);
    for (int offset = 0; offset < 4; offset++) {
        out_indexed(0x3ce, 5, 0x10);
        out_indexed(0x3ce, 6, 0x07);
        out_indexed(0x3c4, 4, 0x02);
        read_byte(0xa000c);
        read_byte(0xa0000 + offset);
        out_indexed(0x3c4, 4, 0x06);
        out_indexed(0x3ce, 6, 0x05);
        out_indexed(0x3ce, 5, 0x01);
        write_byte(0xa0100 + offset, 0x00);
        out_indexed(0x3ce, 5, 0x00);
        for (int map = 0; map < 4; map++) {
            out_indexed(0x3ce, 4, map);
            *p++ = read_byte(0xa0100 + offset);
        }
    }
    check_bytes(got, p - got, copies, "latches copied in write mode 1");

    p = got;
    for (int i = 0; i < 16; i++) {
        set_planar();
        for (int offset = 0; offset < 32; offset++)
            write_byte(0xa0000 + offset, 0x00);
        out_indexed(0x3c4, 4, (i & 3) << 1);
        out_indexed(0x3ce, 5, (i & 2) ? 0x00 : 0x10);
        out_indexed(0x3ce, 6, 0x05 | ((i & 4) >> 1));
        select_page(i & 8);
        for (int offset = 0; offset < 4; offset++)
            write_byte(0xa0000 + offset, 0x11 * (offset + 1));
        select_page(1);
        set_planar();
        for (int map = 0; map < 4; map++) {
            out_indexed(0x3ce, 4, map);
            for (int offset = 0; offset < 4; offset++)
                *p++ = read_byte(0xa0000 + offset);
        }
    }
    check_bytes(got, p - got, writes, "writes");
}

/* Where chain-4 puts bytes, and what it reads and loads in the latches:
   offset (A & FFFCh) | A15:A14 in plane A1:A0, and A16 is not decoded. */
static void
test_chain4(void)
{
    static const uint8_t     seq4[5] = { 0x0e, 0x0c, 0x0e, 0x0e, 0x0e };
    static const uint8_t     gdc6[5] = { 0x05, 0x05, 0x01, 0x03, 0x07 };
    static const uint32_t    base[2][4] = { { 0xa0000, 0xa4000, 0xa8000, 0xac000 }, { 0xa0000, 0xac000, 0xb0000, 0xbc000 } };
    static const uint16_t    offsets[]  = { 0x0000, 0x0001, 0x0002, 0x0003, 0x4001, 0x8002, 0xc003 };
    static const char *const window64 =
        "1112131415162122232425263132333435364142434445461800000011000400"
        "15000140210005402500028031000680350003c0410007c04501000012010400"
        "16010140220105402601028032010680360103c0420107c04602000013020140"
        "23020280330203c0430300001403014024030280340303c044";
    static const char *const window128 =
        "3132333435364142434445463132333435364142434445460c00000031000400"
        "350003c0410007c04501000032010400360103c0420107c046020000330203c0"
        "43030000340303c044";
    static const char *const reads =
        "044444444444444444448444444444c4444444445555555555a666666666f777"
        "777777";
    uint8_t  got[256];
    uint8_t *p;
    uint8_t *count;

    set_mode(&mode_13);
    for (int i = 0; i < 5; i++) {
        const int       wide = (i == 2) || (i == 3);
        const uint32_t *b    = base[wide];

        p = got;
        set_planar();
        for (uint32_t addr = 0; addr < 0x10000; addr += 2)
            svga_writew(0xa0000 + addr, 0x0000, svga);
        out_indexed(0x3c4, 4, seq4[i]);
        out_indexed(0x3ce, 5, 0x40);
        out_indexed(0x3ce, 6, gdc6[i]);
        for (int k = 0; k < 24; k++)
            write_byte(b[k / 6] + (k % 6), (((k / 6) + 1) << 4) | ((k % 6) + 1));
        for (int k = 0; k < 24; k++)
            *p++ = read_byte(b[k / 6] + (k % 6));
        set_planar();
        count  = p++;
        *count = 0;
        for (int map = 0; map < 4; map++) {
            out_indexed(0x3ce, 4, map);
            for (uint32_t addr = 0; (addr < 0x10000) && (*count < 48); addr++) {
                const uint8_t val = read_byte(0xa0000 + addr);

                if (val) {
                    *p++ = map;
                    *p++ = addr & 0xff;
                    *p++ = addr >> 8;
                    *p++ = val;
                    (*count)++;
                }
            }
        }
        check_bytes(got, p - got, wide ? window128 : window64, wide ? "chain-4, 128 KB window" : "chain-4, 64 KB window");
    }

    p = got;
    for (int plane = 0; plane < 4; plane++) {
        out_indexed(0x3c4, 2, 1 << plane);
        for (int i = 0; i < 16; i++)
            write_byte(0xa0000 + ((i >> 2) << 14) + (i & 3), (plane << 6) | ((i >> 2) << 4) | 4 | (i & 3));
    }
    out_indexed(0x3c4, 2, 0x0f);
    out_indexed(0x3c4, 4, 0x0e);
    out_indexed(0x3ce, 5, 0x40);
    for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
        read_byte(0xa0100);
        *p++ = read_byte(0xa0000 + offsets[i]);
        for (int map = 0; map < 4; map++) {
            out_indexed(0x3ce, 4, map);
            outp(0x3d4, 0x22);
            *p++ = inp(0x3d5);
        }
        out_indexed(0x3ce, 4, 0);
    }
    check_bytes(got, p - got, reads, "chain-4 reads and latches");
}

/* Mode 13h displays what was written, from any start address, with bytes,
   words and doublewords written in the plain and in the general way. */
static void
test_mode_13(void)
{
    const mem_mapping_t map = { .write_b = svga_write, .write_w = svga_writew, .write_l = svga_writel, .priv = svga };
    static uint8_t      want[0x10000];

    outp(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        outp(0x3c9, i & 0x3f);
        outp(0x3c9, i >> 6);
        outp(0x3c9, 0);
    }
    for (int xor = 0; xor < 2; xor++) {
        int bad = 0;

        set_mode(&mode_13);
        for (uint32_t i = 0; i < 0x10000; i += 8) {
            for (int k = 0; k < 8; k++)
                want[i + k] = ((i + k) * 73) ^ ((i + k) >> 7) ^ (xor ? 0xa5 : 0);
        }
        /* With latches of zero XOR changes nothing, but it is not plain. */
        set_planar();
        write_byte(0xa0000, 0);
        read_byte(0xa0000);
        set_mode(&mode_13);
        out_indexed(0x3ce, 3, xor ? 0x18 : 0x00);
        for (uint32_t i = 0; i < 0x10000; i += 8) {
            uint16_t w;
            uint32_t l;

            memcpy(&w, &want[i + 2], 2);
            memcpy(&l, &want[i + 4], 4);
            write_byte(0xa0000 + i, want[i]);
            write_byte(0xa0001 + i, want[i + 1]);
            svga_writew(0xa0002 + i, w, svga);
            svga_writel(0xa0004 + i, l, svga);
        }
        vga_window.set(&map);
        bad |= vga_window.len != 0;
        for (uint32_t i = 0; i < 0x10000; i++) {
            const uint8_t *view = svga_debug_ptr_common(0xa0000 + i, 0, 0, svga);

            bad |= (read_byte(0xa0000 + i) != want[i]) || !view || (*view != want[i]);
        }
        check(!bad, xor ? "mode 13h, general writes read back" : "mode 13h, plain writes read back");

        bad = 0;
        for (int start = 0; start <= 0x3000; start += 0x0c00) {
            out_indexed(0x3d4, 0x0c, start >> 8);
            out_indexed(0x3d4, 0x0d, start & 0xff);
            svga->fullchange = 3;
            run_frame();
            svga->fullchange = 3;
            run_frame();
            for (int y = 0; y < 200; y++) {
                const uint32_t *row = &video_monitor_pending->target_buffer->line[(y * 2) + svga->y_add][svga->x_add];

                for (int x = 0; x < 320; x++)
                    bad += row[x * 2] != svga->pallook[want[((start * 4) + (y * 320) + x) & 0xffff]];
            }
        }
        check(!bad, "mode 13h displays what was written");
    }
}

static uint32_t
pixel(int x, int y)
{
    return video_monitor_pending->target_buffer->line[y + svga->y_add][svga->x_add + x];
}

static void
draw_frame(void)
{
    svga->fullchange = 3;
    run_frame();
}

/* The start address is taken as the retrace flag rises. The lower half of the
   memory has color 1, and the upper half color 4. */
static void
test_start_address(void)
{
    static const struct {
        int  after; /* the retrace flag rises: 0 to write before, 1 after */
        int  color; /* of the frame that follows */
    } writes[] = { { 0, 4 }, { 1, 1 } };

    fill_dac();
    for (int i = 0; i < 2; i++) {
        set_mode(&mode_12);
        out_indexed(0x3ce, 1, 0x0f);
        for (uint32_t addr = 0; addr < 0x10000; addr++) {
            if (!(addr & 0x7fff))
                out_indexed(0x3ce, 0, addr ? 4 : 1);
            write_byte(0xa0000 + addr, 0x00);
        }
        run_frame();
        while (!(svga->cgastat & 8) && ((svga->vc != 490) || svga->linepos || writes[i].after))
            svga_poll(svga);
        out_indexed(0x3d4, 0x0c, 0x80);
        run_frame();
        draw_frame();
        check(pixel(0, 0) == svga->pallook[writes[i].color], writes[i].after ? "start address written after the flag rises" : "start address written before the flag rises");
        draw_frame();
        check(pixel(0, 0) == svga->pallook[4], "start address a frame later");
    }
}

/* Mode 3 with a font of blanks, except for a solid character DBh. */
static void
set_text(void)
{
    set_mode(&mode_03);
    set_planar();
    out_indexed(0x3c4, 2, 0x04);
    for (int i = 0; i < 0x2000; i++)
        write_byte(0xa0000 + i, ((i >> 5) == 0xdb) ? 0xff : 0x00);
    set_mode(&mode_03);
    svga->miscout |= 2;
}

static void
put_text(int column, int row, uint8_t chr, uint8_t attr)
{
    write_byte(0xb8000 + (row * 160) + (column * 2), chr);
    write_byte(0xb8001 + (row * 160) + (column * 2), attr);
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

static void
test_cursor(void)
{
    /* CRTC 0Ah and 0Bh, and the lines the cursor had. */
    static const struct {
        uint8_t  start;
        uint8_t  end;
        uint16_t lines;
    } shapes[] = {
        { 0x0d, 0x0e, 0x6000 }, { 0x0d, 0x0d, 0x2000 }, { 0x0e, 0x0d, 0x0000 }, { 0x0d, 0x04, 0x0000 }, { 0x04, 0x02, 0x0000 },
        { 0x00, 0x00, 0x0001 }, { 0x00, 0x0f, 0xffff }, { 0x0f, 0x0f, 0x8000 }, { 0x0f, 0x00, 0x0000 }, { 0x0c, 0x10, 0xf000 },
        { 0x0c, 0x1f, 0xf000 }, { 0x10, 0x1f, 0x0000 }, { 0x10, 0x10, 0x0000 }, { 0x1f, 0x05, 0x0000 }, { 0x1f, 0x1f, 0x0000 },
        { 0x2d, 0x0e, 0x0000 }, { 0x08, 0x07, 0x0000 }, { 0x08, 0x09, 0x0300 }, { 0x01, 0x00, 0x0000 }, { 0x00, 0x1f, 0xffff },
        { 0x0f, 0x10, 0x8000 }
    };
    int bad = 0;

    fill_dac();
    set_text();
    for (int i = 0; i < 80; i++)
        put_text(i, 0, (i < 20) ? 0xdb : ' ', (i < 20) ? 0x84 : 0x07);
    out_indexed(0x3d4, 0x0f, 40);
    for (size_t i = 0; i < sizeof(shapes) / sizeof(shapes[0]); i++) {
        uint16_t lines = 0;

        out_indexed(0x3d4, 0x0a, shapes[i].start);
        out_indexed(0x3d4, 0x0b, shapes[i].end);
        run_frame();
        for (int k = 0; k < 20; k++) {
            draw_frame();
            lines |= row_lines(40 * 9, 0, 0);
        }
        if (lines != shapes[i].lines)
            printf("     cursor %02x %02x: %04x, expected %04x\n", shapes[i].start, shapes[i].end, lines, shapes[i].lines);
        bad += lines != shapes[i].lines;
    }
    check(!bad, "cursor shapes");

    /* CRTC 0Bh bits 6-5 move it to the right. */
    bad = 0;
    out_indexed(0x3d4, 0x0a, 0x00);
    for (int skew = 0; skew < 4; skew++) {
        int seen = 0;

        out_indexed(0x3d4, 0x0b, (skew << 5) | 0x0f);
        run_frame();
        for (int k = 0; k < 20; k++) {
            draw_frame();
            for (int x = 20; x < 80; x++) {
                if (row_lines(x * 9, 0, 0)) {
                    bad += x != (40 + skew);
                    seen++;
                }
            }
        }
        bad += (seen < 8) || (seen > 12);
    }
    check(!bad, "cursor skew and rate");

    /* Bit 0 the cursor and bit 1 a blinking character, from a frame in which
       the character appears. Nothing but the blinking asks for a redraw here. */
    static const int phases[4] = { 2, 3, 0, 1 };

    out_indexed(0x3d4, 0x0b, 0x0f);
    for (int k = 0; k < 20; k++)
        run_frame();
    for (int k = 0; (k < 40) && row_lines(0, 0, 0); k++)
        run_frame();
    for (int k = 0; (k < 40) && !row_lines(0, 0, 0); k++)
        run_frame();
    bad = 0;
    for (int k = 0; k < 32; k++) {
        bad += ((row_lines(0, 0, 0) ? 2 : 0) | (row_lines(40 * 9, 0, 0) ? 1 : 0)) != phases[k >> 3];
        run_frame();
    }
    check(!bad, "cursor and character blinking");
}

/* Blanks with these attributes, one in each row of the screen, and the rows
   that had an underline. */
static void
test_underline(void)
{
    static const uint8_t attrs[20]  = { 0x00, 0x01, 0x07, 0x08, 0x09, 0x0f, 0x10, 0x11, 0x17, 0x21,
                                        0x41, 0x70, 0x71, 0x77, 0x78, 0x79, 0x81, 0x89, 0xf0, 0xf1 };
    static const uint8_t lines[3]   = { 0x0f, 0x05, 0x1f };

    fill_dac();
    for (int columns = 40; columns <= 80; columns += 40) {
        const int width = (columns == 40) ? 18 : 9;

        set_text();
        if (columns == 40)
            out_indexed(0x3c4, 1, 0x08);
        out_attr(0x10, 0x04);
        outp(0x3c0, 0x20);
        out_indexed(0x3d4, 0x0a, 0x20);
        for (int i = 0; i < 20; i++) {
            for (int k = 0; k < 80; k++)
                put_text(k, i, ' ', attrs[i]);
        }
        for (int i = 0; i < 3; i++) {
            int bad = 0;

            out_indexed(0x3d4, 0x14, lines[i]);
            run_frame();
            draw_frame();
            for (int row = 0; row < 20; row++) {
                const int      under = (row == 1) || (row == 4) || (row == 16) || (row == 17);
                const uint16_t want  = (under && (lines[i] < 16)) ? (1 << lines[i]) : 0;

                bad += row_lines(width * 2, row, attrs[row] >> 4) != want;
                bad += want && (pixel(width * 2, (row * 16) + lines[i]) != svga->pallook[attrs[row] & 15]);
                bad += row_lines((width * 3) - 1, row, attrs[row] >> 4) != 0;
            }
            check(!bad, (columns == 40) ? "underline, 40 columns" : "underline, 80 columns");
        }
    }
}

/* The rows of the picture that are in the lines around a split, with lines
   doubled by CRTC 9 bit 7 or by its maximum scan line. */
static void
test_split(void)
{
    /* CRTC 18h, the first line with row 0 again, and how many have it. */
    static const int splits[2][8][3] = {
        { { 100, 101, 2 }, { 101, 102, 2 }, { 102, 103, 2 }, { 103, 104, 2 }, { 104, 105, 2 }, { 105, 106, 2 }, { 0, 1, 1 }, { 1, 2, 2 } },
        { { 100, 101, 2 }, { 101, 102, 2 }, { 102, 103, 2 }, { 103, 104, 2 }, { 104, 105, 2 }, { 105, 106, 2 }, { 0, 1, 2 }, { 1, 2, 2 } }
    };

    fill_dac();
    for (int doubled = 0; doubled < 2; doubled++) {
        int bad = 0;

        set_mode(&mode_12);
        out_indexed(0x3ce, 1, 0x0f);
        for (int addr = 0; addr < (240 * 80); addr++) {
            out_indexed(0x3ce, 0, ((addr / 80) % 15) + 1);
            write_byte(0xa0000 + addr, 0x00);
        }
        out_indexed(0x3d4, 0x11, 0x0c);
        out_indexed(0x3d4, 0x07, 0x2e);
        for (int i = 0; i < 8; i++) {
            const int *split = splits[doubled][i];

            out_indexed(0x3d4, 0x09, doubled ? 0x01 : 0x80);
            out_indexed(0x3d4, 0x18, split[0]);
            run_frame();
            draw_frame();
            for (int y = 0; y < 140; y++) {
                const int row = (y < split[1]) ? (y / 2) : ((y - split[1] + 2 - split[2]) / 2);

                bad += pixel(0, y) != svga->pallook[(row % 15) + 1];
            }
        }
        check(!bad, doubled ? "split, two scan lines in a row" : "split, doubled scan lines");
    }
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
        { { 0x14, 0x0c, 0xff }, { 0x12, 0x33, 0xc5 }, "mode 13h, color select" },
        { { 0x14, 0x07, 0x10, 0xc1, 0xff }, { 0x12, 0x33, 0xc5 }, "mode 13h, color select for bits 5 and 4" },
        { { 0x12, 0x05, 0xff }, { 0x10, 0x11, 0x45 }, "mode 13h, color plane enable" }
    };
    static const uint8_t fill[3] = { 0x12, 0x33, 0xc5 };

    fill_dac();
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        int bad = 0;

        for (int k = 0; k < 3; k++) {
            set_mode(&mode_13);
            for (int addr = 0; addr < 1280; addr++)
                write_byte(0xa0000 + addr, fill[k]);
            for (int n = 0; (n < 10) && (tests[i].attrs[n] != 0xff); n += 2)
                out_attr(tests[i].attrs[n], tests[i].attrs[n + 1]);
            outp(0x3c0, 0x20);
            /* The DAC mask comes after the palette. */
            for (int dac_mask = 0xff; dac_mask >= 0xf0; dac_mask -= 0x0f) {
                outp(0x3c6, dac_mask);
                run_frame();
                draw_frame();
                for (int x = 0; x < 640; x++)
                    bad += pixel(x, 0) != svga->pallook[tests[i].entries[k] & dac_mask];
            }
            outp(0x3c6, 0xff);
        }
        check(!bad, tests[i].what);
    }
}

static uint8_t
in_attr(uint8_t index)
{
    inp(0x3da);
    outp(0x3c0, index);
    return inp(0x3c1);
}

/* 3C1h is not written, and the palette is out of reach while the display
   has it. */
static void
test_palette_access(void)
{
    uint8_t got[5];

    set_mode(&mode_12);
    inp(0x3da);
    outp(0x3c0, 0x01);
    outp(0x3c1, 0x3e);
    outp(0x3d4, 0x24);
    got[0] = inp(0x3d5);
    got[1] = 0x01;
    got[2] = in_attr(0x01);
    inp(0x3da);
    outp(0x3c0, 0x21);
    got[3] = inp(0x3c1);
    outp(0x3c0, 0x3e);
    got[4] = in_attr(0x01);
    check_bytes(got, 5, "9101013f01", "3C1h and the palette");
}

/* The bits of an indexed register that change when it is written. */
static uint8_t
flip(uint16_t port, uint8_t index, uint8_t bits)
{
    uint8_t old;
    uint8_t now;

    outp(port, index);
    old = inp(port + 1);
    outp(port + 1, old ^ bits);
    now = inp(port + 1);
    outp(port + 1, old);
    return now ^ old;
}

/* The bits there are in the registers, and what the others read. */
static void
test_register_bits(void)
{
    static const uint8_t crtc[17][2] = { { 0x03, 0x80 }, { 0x08, 0xff }, { 0x09, 0xdf }, { 0x0a, 0xff }, { 0x0b, 0xff }, { 0x0c, 0xff },
                                         { 0x0d, 0xff }, { 0x0e, 0xff }, { 0x0f, 0xff }, { 0x11, 0x40 }, { 0x13, 0xff }, { 0x14, 0xff },
                                         { 0x16, 0x80 }, { 0x17, 0x7b }, { 0x18, 0xff }, { 0x10, 0x00 }, { 0x12, 0x00 } };
    static const uint8_t seq[7]      = { 0xfc, 0xe0, 0xff, 0xff, 0xff, 0xff, 0xff };
    uint8_t              got[64];
    uint8_t             *p = got;

    set_mode(&mode_12);
    out_indexed(0x3d4, 0x11, 0x0c);
    for (int i = 0; i < 7; i++)
        *p++ = flip(0x3c4, i, seq[i]);
    check_bytes(got, p - got, "00200f3f0e0000", "sequencer bits");

    p = got;
    for (int i = 0; i < 16; i++)
        *p++ = flip(0x3ce, i, 0xff);
    check_bytes(got, p - got, "0f0f0f1ff3fb0f0fff00000000000000", "graphics controller bits");

    p = got;
    for (int i = 0; i < 17; i++)
        *p++ = flip(0x3d4, crtc[i][0], crtc[i][1]);
    check_bytes(got, p - got, "807fdf3f7fffffffff40ff7f806bff0000", "CRTC bits");

    p = got;
    for (int i = 0; i < 32; i++) {
        const uint8_t old = in_attr(i);

        out_attr(i, ~old);
        *p++ = in_attr(i) ^ old;
        out_attr(i, old);
    }
    check_bytes(got, p - got, "3f3f3f3f3f3f3f3f3f3f3f3f3f3f3f3fefff3f0f0f000000efff3f0f0f000000", "attribute controller bits");

    p = got;
    for (uint16_t port = 0x3c4; port != 0x3e4; port += (port == 0x3c4) ? 0x0a : ((port == 0x3ce) ? 0x06 : 0x10)) {
        outp(port, 0xff);
        *p++ = inp(port);
    }
    inp(0x3da);
    outp(0x3c0, 0xff);
    *p++ = inp(0x3c0);
    inp(0x3da);
    check_bytes(got, p - got, "070fbf3f", "index registers");

    set_mode(&mode_12);
    p = got;
    for (int i = 0; i < 16; i++) {
        outp(0x3c4, i);
        *p++ = inp(0x3c5);
    }
    for (int i = 0xf0; i < 0x100; i++) {
        outp(0x3ce, i);
        *p++ = inp(0x3cf);
    }
    check_bytes(got, p - got, "03010f00060f0f0f03010f00060f0f0f00000000000005" "0fff0f0f0f0f0f0f0f", "sequencer and graphics controller");

    p    = got;
    *p++ = inp(0x3cc);
    outp(0x3c2, got[0] ^ 0x30);
    got[0] ^= inp(0x3cc);
    outp(0x3da, 0xff);
    *p++ = inp(0x3ca);
    outp(0x3da, 0x00);
    *p++ = inp(0x3ca);
    check_bytes(got, p - got, "203b00", "miscellaneous output and feature control");

    /* All ports in mode 3, except for the monitor sense in 3C2h bit 4 and the
       color bits 5 and 4 of 3DAh, which depend on the picture. */
    set_mode(&mode_03);
    outp(0x3c8, 0);
    for (int i = 0; i < 6; i++)
        outp(0x3c9, 0);
    svga->cgastat = 0x00;
    svga->dispon  = 0;
    outp(0x3c7, 0);
    outp(0x3c4, 2);
    outp(0x3ce, 5);
    outp(0x3d4, 1);
    p = got;
    for (int port = 0x3c0; port < 0x3da; port++)
        *p++ = inp(port);
    got[0x3c2 - 0x3c0] |= 0x10;
    *p++ = inp(0x3da) & ~0x30;
    check_bytes(got, p - got, "203f70010203ff03010000ff67ff0510ffffffff014fffffffff04", "every port");
}

/* 3C3h bit 0 takes the card off the bus, except for 3C3h. */
static void
test_video_enable(void)
{
    uint8_t got[8];

    set_mode(&mode_03);
    outp(0x3c4, 2);
    got[0] = inp(0x3c3);
    outp(0x3c3, 0x00);
    got[1] = inp(0x3c3);
    got[2] = inp(0x3cc);
    got[3] = inp(0x3c5);
    check(!svga->mapping.enable, "3C3h switches the memory off");
    outp(0x3cc, 0x00);
    outp(0x3c2, 0x00);
    outp(0x3c3, 0x01);
    check(svga->mapping.enable, "3C3h switches the memory on");
    got[4] = inp(0x3c3);
    got[5] = inp(0x3cc);
    check_bytes(got, 6, "0100ffff0167", "3C3h switches the registers");

    /* Also when the CRTC is at 3B4h. */
    outp(0x3c2, 0x66);
    out_indexed(0x3b4, 0x0f, 0x5a);
    outp(0x3c3, 0x00);
    got[0] = inp(0x3b5);
    outp(0x3c3, 0x01);
    got[1] = inp(0x3b5);
    got[2] = inp(0x3d5);
    check((got[0] == 0xff) && (got[1] == 0x5a) && (got[2] == 0xff), "3C3h with monochrome addresses");
}

/* The vertical retrace interrupt, as far as it was seen on the PS/2: bit 7 of
   3C2h and the requests made after each write of CRTC 11h. */
static void
test_interrupt(void)
{
    static const struct {
        uint8_t     crtc11;
        int         frames;
        uint8_t     bit7;
        int         requests;
        const char *what;
    } steps[] = {
        { 0x2e, 2, 0x00, 0, "interrupt held clear and disabled"     },
        { 0x3e, 0, 0x00, 0, "interrupt armed, disabled"             },
        { 0x3e, 2, 0x00, 0, "interrupt disabled for two frames"     },
        { 0x1e, 0, 0x80, 0, "interrupt enabled after the event"     },
        { 0x1e, 2, 0x80, 0, "interrupt not cleared for two frames"  },
        { 0x0e, 0, 0x00, 0, "interrupt cleared"                     },
        { 0x1e, 0, 0x00, 0, "interrupt armed again"                 },
        { 0x1e, 2, 0x80, 1, "interrupt requested at the next event" },
        { 0x0e, 2, 0x00, 1, "interrupt cleared after the request"   }
    };

    set_mode(&mode_03);
    run_frame();
    check(!(inp(0x3c2) & 0x80) && !irq_requests, "no interrupt in the BIOS modes");
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        out_indexed(0x3d4, 0x11, steps[i].crtc11);
        for (int k = 0; k < steps[i].frames; k++)
            run_frame();
        check(((inp(0x3c2) & 0x80) == steps[i].bit7) && (irq_requests == steps[i].requests), steps[i].what);
    }

    /* Once for each time it is cleared, as a handler does. */
    irq_requests = 0;
    for (int i = 0; i < 5; i++) {
        out_indexed(0x3d4, 0x11, 0x0e);
        out_indexed(0x3d4, 0x11, 0x1e);
        run_frame();
    }
    run_frame();
    check(irq_requests == 5, "one request for each time it is cleared");
    out_indexed(0x3d4, 0x11, 0x0e);
}

/* A renderer that stands in for that of the P70's panel. */
static void
panel_render(svga_t *dev)
{
    svga_render_8bpp_lowres(dev);
}

/* The panel's renderer must not change how far mode 13h is panned. */
static void
test_panel_panning(void)
{
    void (*render)(svga_t *dev);
    int  panned[2];

    set_mode(&mode_13);
    out_attr(0x33, 0x02);
    run_frame();
    run_frame();
    panned[0] = svga->scrollcache;

    render       = svga->render;
    svga->plasma = vga;
    svga->render = panel_render;
    run_frame();
    run_frame();
    panned[1]    = svga->scrollcache;
    svga->render = render;
    svga->plasma = NULL;
    out_attr(0x33, 0x00);

    check((panned[0] == 2) && (panned[1] == 2), "mode 13h is panned as far with the panel of the P70");
}

/* The card in an 8086 PS/2, as its BIOS switches it on. The bus is 8 bits wide there, and the
   words written to 46E8h arrive as bytes. */
static void
test_card_enable(void)
{
    static const device_t info = { .name = "IBM VGA card" };
    const svga_t         *card;

    machine_name = "ibmps2_m30";
    card         = &((vga_t *) vga_device.init(&info))->svga;
    check(!card->mapping.enable, "the card starts switched off in a Model 30");
    outp(0x46e8, 0x16);
    outp(0x46e9, 0x02);
    outp(0x0102, 0x01);
    check(!card->mapping.enable, "the card is off during its setup");
    outp(0x46e8, 0x0e);
    outp(0x46e9, 0x02);
    check(card->mapping.enable, "46E8h switches the card on");
    check((inp(0x46e8) == 0x0e) && (inp(0x46e9) == 0x02), "46E8h reads back");
    outp(0x46e8, 0x06);
    check(!card->mapping.enable, "46E8h switches the card off");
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
    test_display_flag();
    test_display_width();
    test_dac();
    test_undocumented();
    test_palette_access();
    test_register_bits();
    test_video_enable();
    test_interrupt();
    test_odd_even();
    test_chain4();
    test_mode_13();
    test_start_address();
    test_cursor();
    test_underline();
    test_split();
    test_palette_13();
    test_panel_panning();
    test_card_enable();

    printf("%s\n", failed ? "FAILED" : "All IBM VGA checks passed.");
    return failed != 0;
}
