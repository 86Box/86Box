/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the IBM Multistation 5550-A, B, M, 5535-M and 3477-S.
 * 
 *          The IBM 5550 was launched with three models:
 *            5551-Axx: 12" monochrome CRT with 16x16 font
 *                       (replaced by model D)
 *            5551-Bxx: 15" monochrome CRT with 24x24 font
 *                       (replaced by model G, J, M)
 *            5551-Cxx: 14" color CRT with 16x16 font
 *                       (replaced by model E, H, K, P)
 *          These first-gen models have 1-3 DSQD diskette drives.
 *          You need select "Type: 5.25" 720k" in the Settings dialog - Floppy & CD-ROM drives.
 * 
 *          Currently, this module supports model A and B configurations without hard disk.
 *          You can run the RNA test. Turn on 'test mode' in the Machine settings, run the machine,
 *          input 1 to 14 number (depend on the model) and press R-Ctrl key.
 * 
 * Authors: Akamaki
 *          WNT50
 *
 *          Copyright 2026 Akamaki.
 *          Copyright 2026 WNT50.
 */

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <wchar.h>
#include <stdarg.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include "cpu.h"
#include <86box/i8018x.h>
#include <86box/timer.h>
#include <86box/io.h>
#include <86box/dma.h>
#include <86box/pic.h>
#include <86box/ppi.h>
#include <86box/nmi.h>
#include <86box/mem.h>
#include <86box/device.h>
#include <86box/lpt.h>
#include <86box/nvr.h>
#include <86box/keyboard.h>
#include <86box/rom.h>
#include <86box/fdd.h>
#include <86box/fdc.h>
#include <86box/fdc_ext.h>
#include <86box/serial.h>
#include <86box/snd_speaker.h>
#include <86box/video.h>
#include <86box/machine.h>
#include <86box/plat_unused.h>
#define EMU_DEVICE_H
#include <86box/pit.h>
#include <86box/mouse.h>

#define EPOCH_VRAM_SBCS        0x38000
#define EPOCH_VRAM_SBEX        0x30000
#define EPOCH_INVALIDACCESS8       0xffu
#define EPOCH_INVALIDACCESS16      0xffffu
#define EPOCH_INVALIDACCESS32      0xffffffffu
#define EPOCH_SIZE_VRAM            (256 * 1024) /* 0x40000 */
#define EPOCH_SIZE_CRAM            (4 * 1024)   /* 0x1000 */
#define EPOCH_MASK_A000            0x1ffff
#define EPOCH_MASK_VRAM            0x3ffff
#define EPOCH_MASK_CRAM            0xfff
#define EPOCH_HIRAM_BASE           0xE1000
#define EPOCH_HIRAM_SIZE           (60 * 1024)  /* 0xF000 */
/* The 3477-S's character generator sits at E8000-EFFFFh as eight
   32 KB banks; bits 7-5 of port 0x400 pick the one the CPU sees. */
#define EPOCH_GEN_BASE             0xE8000
#define EPOCH_GEN_SIZE             0x8000
#define EPOCH_GEN_BANKS            8
#define EPOCH_PIXELCLOCK24         40000000.0    /* 40 MHz interlaced */
#define EPOCH_PIXELCLOCK16         20000000.0    /* 20 MHz interlaced (not confirmed) */
#define EPOCH_CONFIG_MONO16 0 /* Model 5551-Axx (Font 16, monochrome) */
#define EPOCH_CONFIG_MONO24 1 /* Model 5551-Bxx (Font 24, monochrome) */

/* Optional kanji font card: a page ROM behind a 32KB or 48KB RAM window
   at F0000h. Only installed when its ROM image is present, so a machine
   without the card behaves exactly as before. */
#define EPOCH_FONTCARD_WIN_ADDR 0xf0000
#define EPOCH_FONTCARD_WIN_SIZE 0x8000
#define EPOCH_FONTCARD_ROM_OLD  0 /* Old font card ROM revision (94X1372) */
#define EPOCH_FONTCARD_ROM_NEW  1 /* New font card ROM revision (65X1460) */
#define EPOCH_FONTCARD_ROM_SIZE (512 * 1024) /* Font card ROM size (512K) */
#define EPOCH_FONTCARD_ROM_PATH_OLD "roms/machines/ibm5535/94X1372.BIN"
#define EPOCH_FONTCARD_ROM_PATH_NEW "roms/machines/ibm5535/65X1460.BIN"
#define EPOCH_FONTCARD_ROM_PATH_5550M "roms/machines/ibm5550m/65X2456.BIN"
#define EPOCH_FONTCARD_ROM_PATH_K16 "roms/machines/ibm5550/FONTK16.BIN"
#define EPOCH_FONTCARD_ROM_PATH_K24 "roms/machines/ibm5550/FONTK24.BIN"
#define EPOCH_FONTCARD_ROM_PATH_K52 "roms/machines/ibm5550/FONTK52.BIN"
#define EPOCH_FONTCARD_ROM_PATH_P24 "roms/machines/ibm5550/FONTP24.BIN"

/* Korean (Hangul) and Traditional Chinese version of Multistation DOS are not dumped yet,
   so font image cannot be generated. They would have ID 4 and 8 for codepages 934 and 938. */
#define EPOCH_FONTCARD_CHARSET_NONE 0 /* Software font only, no font card will be available */
#define EPOCH_FONTCARD_CHARSET_KJ16 1 /* Code page 932 Japanese, Font 16 ($SYS1Z16.FNT) */
#define EPOCH_FONTCARD_CHARSET_KJ24 2 /* Code page 932 Japanese, Font 24 ($SYS1Z24.FNT) */
#define EPOCH_FONTCARD_CHARSET_KJ52 3 /* Code page 932 Japanese, 5250 Kanji emulation */
#define EPOCH_FONTCARD_CHARSET_HANS 6 /* Code page 936 Simplified Chinese, Font 24 */

#define EPOCH_FONTCARD_IO_NONE 0   /* No font card */
#define EPOCH_FONTCARD_IO_FONT24 1 /* Font 24 card is installed */
#define EPOCH_FONTCARD_IO_FONT16 2 /* Font 16 card is installed */

/* IBM 3477-S font card: FNT1/FNT2 are the two 512 KB halves of the 1 MB
   character-generator image (its first page carries the model letter the
   ROS compares); AUX is an auxiliary dump of the display's 13x22 SBCS fonts
   (which checksum should be 0), loaded into eight 32 KB generator banks. */
#define EPOCH_FONTCARD_ROM_PATH_FNT1 "roms/machines/ibm3477/35F3537.BIN"
#define EPOCH_FONTCARD_ROM_PATH_FNT2 "roms/machines/ibm3477/35F3538.BIN"
#define EPOCH_FONTCARD_AUX_PATH_3477 "roms/machines/ibm3477/65X5821.BIN"
#define EPOCH_FONTCARD_ROM_SIZE_3477 (2 * EPOCH_FONTCARD_ROM_SIZE)

#define EPOCH_FONTCARD_DELAY 4

#define LC_INDEX                0x3D0
#define LC_DATA                 0x3D1
#define LC_HORIZONTAL_TOTAL     0x00 /* -1 */
#define LC_HORIZONTAL_DISPLAYED 0x01
#define LC_H_SYNC_POSITION      0x02
#define LC_SYNC_WIDTH           0x03
#define LC_VERTICAL_TOTAL       0x04 /* -1 */
#define LC_V_TOTAL_ADJUST       0x05
#define LC_VERTICAL_DISPLAYED   0x06
#define LC_V_SYNC_POSITION      0x07
#define LC_INTERLACE_AND_SKEW   0x08
#define LC_MAXIMUM_SCAN_LINE    0x09 /* -1 */
#define LC_CURSOR_ROW_START     0x0A
#define LC_CURSOR_ROW_END       0x0B
#define LC_START_ADDRESS_HIGH   0x0C
#define LC_START_ADDRESS_LOW    0x0D
#define LC_CURSOR_LOC_HIGH      0x0E
#define LC_CURSOR_LOC_LOWJ      0x0F
#define LC_LIGHT_PEN_HIGH       0x10
#define LC_LIGHT_PEN_LOW        0x11
#define LS_ENABLE               0x3D2
#define LS_DISABLE              0x3D3
#define LS_MODE                 0x3D8
#define LS_MONSENSE             0x3DA
// #define LV_PORT                 0x3E8
// #define LV_PALETTE_0            0x00
// #define LV_MODE_CONTROL         0x10
// #define LV_OVERSCAN_COLOR       0x11
// #define LV_COLOR_PLANE_ENAB     0x12
// #define LV_PANNING              0x13
// #define LV_VIEWPORT1_BG         0x14
// #define LV_VIEWPORT2_BG         0x15
// #define LV_VIEWPORT3_BG         0x16
// #define LV_BLINK_COLOR          0x17
// #define LV_BLINK_CODE           0x18
// #define LV_GR_CURSOR_ROTATION   0x19
// #define LV_GR_CURSOR_COLOR      0x1A
// #define LV_GR_CURSOR_CONTROL    0x1B
// #define LV_COMMAND              0x1C
// #define LV_VP_BORDER_LINE       0x1D
// #define LV_SYNC_POLARITY        0x1F
// #define LV_CURSOR_CODE_0        0x20
// #define LV_GRID_COLOR_0         0x34
// #define LV_GRID_COLOR_1         0x35
// #define LV_GRID_COLOR_2         0x36
// #define LV_GRID_COLOR_3         0x37
// #define LV_ATTRIBUTE_CNTL       0x38
// #define LV_CURSOR_COLOR         0x3A
// #define LV_CURSOR_CONTROL       0x3B
// #define LV_RAS_STATUS_VIDEO     0x3C
// #define LV_PAS_STATUS_CNTRL     0x3D
// #define LV_IDENTIFICATION       0x3E
// #define LV_OUTPUT               0x3E
// #define LV_COMPATIBILITY        0x3F

#define TIMER_CTR_0 0 /* DMA */
#define TIMER_CTR_1 1 /* PIT */
#define TIMER_CTR_2 2 /* Speaker */

#define EPOCH_IRQ3_BIT (1 << 3) /* Keyboard */
#define EPOCH_IRQ6_BIT (1 << 6) /* PIT */
#define EPOCH_IRQ7_BIT (1 << 7) /* Software timer */

/* The 5535-M's IPL restarts POST at a given stage by writing the stage number
   into the IIP diagnostic register file (index 0x10 of 0x368/0x36A) and then
   writing 0x4F to port 0xA1; the board pulses the processor's reset and the
   reset entry reads the stage back. The pulse is delayed by this much so
   the instructions the IPL puts between the two writes still run. */
#define EPOCH_RESET_PULSE 25 /* microseconds */

/* Software timer (port 0xA6) timings, in microseconds.
   Writing 1 arms a free-running timer: first raises IRQ7 after a short delay
   (long enough for the ROM to have written the IMR), then keeps raising IRQ7
   periodically. Writing 0 from the IRQ handler acknowledges (keeps the timer
   running); writing 0 from normal code (FE67:0191 DMA-test cleanup) disarms it.
   The ROM BAT checks five IRQ7 interrupts arrive while its handler is running. */
#define EPOCH_SWTIMER_FIRST  10    /* first IRQ7 delay after arming */
#define EPOCH_SWTIMER_PERIOD 20000 /* 20 ms free-running period (5535-M) */
#define EPOCH_SWTIMER_PERIOD_5550 32000 /* 32 ms: the BAT delay loop (65536 LOOPs at
                                          about 17 clocks) must see exactly 5 interrupts */

/* Address for 16-128 bytes NVRAM in the file (internal use) */
#define EPOCH_NVRAM_INDEX 0x100

/* Index of 17 bytes RTC in nibble */
enum epoch_nvr_ADDR {
    epoch_nvr_SECOND1,
    epoch_nvr_SECOND10,
    epoch_nvr_MINUTE1,
    epoch_nvr_MINUTE10,
    epoch_nvr_HOUR1,
    epoch_nvr_HOUR10,
    epoch_nvr_WEEKDAY,
    epoch_nvr_DAY1,
    epoch_nvr_DAY10,
    epoch_nvr_MONTH1,
    epoch_nvr_MONTH10,
    epoch_nvr_YEAR1,
    epoch_nvr_YEAR10,
    epoch_nvr_UNKOWN_D,
    epoch_nvr_UNKOWN_E,
    epoch_nvr_UNKOWN_F,
    epoch_nvr_CONTROL /* Internal data for configuration port (I/O 360h) */
};

#ifndef RELEASE_BUILD
// #define ENABLE_EPOCH_LOG 1
#endif

#ifdef ENABLE_EPOCH_LOG
// #define ENABLE_EPOCH_DEBUGIO 1
// #define ENABLE_EPOCH_DEBUGKBD 1
int epoch_do_log = ENABLE_EPOCH_LOG;

static void
epoch_log(const char *fmt, ...)
{
    va_list ap;

    if (epoch_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define epoch_log(fmt, ...)
#endif
#ifdef ENABLE_EPOCH_DEBUGIO
#    define epoch_iolog epoch_log
#else
#    define epoch_iolog(fmt, ...)
#endif
#ifdef ENABLE_EPOCH_DEBUGKBD
#    define epoch_kbdlog epoch_log
#else
#    define epoch_kbdlog(fmt, ...)
#endif


typedef struct epoch_t {
    struct monitor_t *monitor;
    video_timing_t    timing;
    mem_mapping_t cmapping;

    /* The IPLs' register walk covers the whole byte range (up to 0xE5 on the
       3477-S's ROS), so every index has to have storage behind it. */
    uint16_t crtc[256];
    // uint16_t crtc_vpreg[128];
    // uint8_t  crtc_vpsel;
    uint8_t  crtmode;
    // uint8_t  attrc[0x40];
    // int      attraddr, attrff;
    // int      attr_palette_enable;
    int      outflipflop;
    int      inflipflop;
    int      iolatch;

    int crtcaddr;

    uint8_t cgastat;

    // int      writemode, readplane;
    // uint8_t  planemask;

    uint8_t  egapal[16];
    uint32_t pallook[64];
    PALETTE  vgapal;

    int      vtotal, dispend, vsyncstart, vblankstart;
    int      hdisp, htotal, hdisp_time, rowoffset;
    int      lowres;
    int      rowcount;
    double   clock;
    uint32_t memaddr_latch, ca_adj;

    uint64_t   dispontime, dispofftime;
    pc_timer_t timer;
    uint64_t   epochconst;

    int dispon;
    int hdisp_on;

    uint32_t memaddr, memaddr_backup, cursoraddr;
    int      vc;
    int      scanline;
    int      linepos, vslines, linecountff;
    int      cursorvisible, cursoron, blink;
    int      scrollcache;
    int      char_width;
    int      font24;
    double   pixelclock;

    int firstline, lastline;
    int firstline_draw, lastline_draw;
    int displine;
    int oddeven;

    /* Attribute Buffer E0000-E0FFFh (4 KB) */
    uint8_t *cram;
    /* Auxiliary RAM E1000-EFFF Fh (60 KB) on the 3477-S */
    uint8_t *hiram;
    /* Character generator banks behind E8000-EFFFFh on the 3477-S. */
    uint8_t *gen;
    uint8_t  genbank;
    uint8_t  dispctrl;
    /* The IPL's 55-glyph generator, decoded into A0000; valid until the guest
       selects a font-card page or switches mode. */
    int      plane_font;
    /* SBCS Font Buffer D8000-DBFFFh (16 KB) */
    /* APA Buffer A0000-DFFFFh (256 KB) */
    uint8_t *vram;
    mem_mapping_t cmap, vmap, paritymap, hiram_map;
    /* Kanji font card (optional): the card's page ROM and the 32 or 48 KB
       window RAM the guest sees at F0000h. */
    uint8_t      *fontcard_rom;
    uint8_t      *fontcard_win;
    uint32_t      fontcard_page;
    uint32_t      fontcard_pages;
    uint32_t      fontcard_rom_size;
    int           fontcard_isnew;
    int           fontcard_enabled;
    int           fontcard_io;
    int           fontcard_charset;
    mem_mapping_t fontcard_map;
    // uint8_t *changedvram;
    uint32_t vram_display_mask;

    int parityerror;
    int parityenabled;
    uint8_t parityerroraddr;
    int lowmemorydisabled;
    int crtioenabled;

    int fullchange;

    void (*render)(struct epoch_t *epoch);

    nvr_t nvr;
    int nvrdata;
    int nvrexindex;

    /* Software timer (IRQ7) control, port 0xA6 */
    pc_timer_t swtimer_timer;
    uint8_t swtimer;

    int testmode;

    /* 5535-M status/diagnostic register file: index port 0x368, data port
       0x36A. It latches the POST error code (indices 0x10-0x14) and is read
       back by the IPL to report the previous failure, so it is deliberately
       left untouched by epoch_reset(). <-- Moved to nvr */
    // uint8_t diag_index;
    // uint8_t diag_reg[0x100];

    /* Set once the IPL has asked for a POST restart, and cleared by a hard
       reset: port 0xA0 reads it back on bit 3 and the IPL's reset entry uses
       it to tell a restart request from a power-on. resetarmed holds the
       stage request until the 0x4F restart command on port 0xA1. */
    int warmstart;
    int resetarmed;
    int bat_count;

    /* One-shot pulse that restarts the processor. */
    pc_timer_t pulse_timer;

    /* 5535-M memory configuration block (ports 0x280-0x28A, 5535-M only -
       5550's IPL never touches these). 0x284 reads a block-present bitmap
       (bit set = block absent), 0x288 takes a 16-bit configuration value,
       0x282/0x28A take block control bytes, and 0x286 reads back the high
       half of that value plus a nibble mirroring the two control bits of
       the last 0x282/0x28A write. A write to 0x280 clears the block back
       to that power-on state (the IPL does it before its 0x286 checks). */
    uint16_t mem_present;
    uint16_t mem_cfg;
    uint8_t mem_ctrl;

    /* Parity state of RAM, one bit per byte (the planar stores a parity bit
       with every byte). A set bit means the byte was last written while parity
       update was disabled, so its parity is stale; reading it back with updating
       enabled raises the error. Both IPLs use the "disable -> write -> enable ->
       read" sequence on port 0xA0h, but they doit per address - the 5535-M's walk
       at F87CA re-checks the latch against 0xA1 for every 64/128/256/512K boundary
       it reads, and the 5550's walk (a routine copied to 0200:0 by FC5CC) writes
       whole blocks and requires the latch to stay clear - so the stale state has
       to be per byte and not a single flag. */
    uint8_t *paritybad;
    /* Port 0xA0 bit 3: parity error test mode. While set, every checked read
       reports an error and every write leaves a stale parity bit; it is a level,
       cleared only by the next write to port 0xA0 (the 5535-M's F87CA re-arms it
       once and then reads each boundary in turn, and clears it with out A0h,40h
       before the 0xCCCC write that must then fail the read). */
    int parityforce;
    /* 3477-S only: a write to A0h with bit 7 going 0->1 arms one forced parity
       error, so its NMI test at F800:01F7 sees exactly one interrupt per loop. */
    int parityarm;

    /* 5550-M only: Bank selector for 384/768 KB bank-switched memory. */
    int bank_select;

    serial_t *uart[2]; /* uart[0]: COM1 (0x378), uart[1]: COM2 (0x278) */
} epoch_t;

/* Set by machine_xt_ibm5535_init() before the system unit is added: the IBM
   5535-M is the same platform with a 286 and a different IPL, and it moves
   the software timer's arm/ack from port 0xA6 to bit 0 of port 0xA0. */
static int epoch_is_5535 = 0;
static int epoch_is_5550m = 0;
static int epoch_is_3477 = 0;

/* ---- 3477-S system ROS paging ------------------------------------------
   The 32 KB window at F8000-FFFFF is selected by port 0x390 bit 7. The two
   32 KB chips interleave into a 64 KB image whose halves are self-contained
   (each carries its own reset stub at page offset 0x7FF0), so the halves are
   two pages: page 0 boots, page 1 is handed over to by the ROS. */
static mem_mapping_t epoch_rom_map;
static uint8_t      *epoch_rom_sel;
static uint8_t      *epoch_rom_page[2];
static int           epoch_rom_pages = 0;

static uint8_t
epoch_rom_readb(uint32_t addr, UNUSED(void *priv))
{
    return epoch_rom_sel ? epoch_rom_sel[addr & 0x7fff] : 0xff;
}

static uint16_t
epoch_rom_readw(uint32_t addr, UNUSED(void *priv))
{
    if (epoch_rom_sel == NULL)
        return 0xffff;
    return *(uint16_t *) &epoch_rom_sel[addr & 0x7ffe];
}

static void
epoch_rom_select(uint8_t val)
{
    int page;

    if (epoch_rom_pages == 0)
        return;
    /* Bit 7 selects the page: the 0x00/0x02 writes seen around both halves
       mean "page 0", and bit 1 is an unrelated control bit. */
    page = (val & 0x80) ? 1 : 0;
    if (page >= epoch_rom_pages)
        page = 0;
    epoch_rom_sel = epoch_rom_page[page];
    /* Instruction fetches go through the mapping's exec pointer, so it has to
       follow the page along with the read pointer. */
    mem_mapping_set_exec(&epoch_rom_map, epoch_rom_sel);
}

static void     epoch_reset(void *priv);
static void     epoch_recalctimings(epoch_t *epoch);
static void     epoch_fontcard_set_page(epoch_t *epoch, uint32_t page);

/*
[IRQ]
The IBM 5550 has different IRQ assignments like the 6580 Displaywriter System.

| IRQ | 5550       | Displaywriter                      | PC/XT            |
| --- | ---------- | ---------------------------------- | ---------------- |
| 0   | ?          | Incoming data for printer sharing  | Timer            |
| 1   | Async Comm | Transfer data to commo data link   | Keyboard         |
| 2   | Fixed Disk | Printer and Mag Card data transfer | Reserved         |
| 3   | Keyboard   | Keyboard incoming data             | Async Comm (Sec) |
| 4   | Diskette   | Diskette interrupt                 | Async Comm (Pri) |
| 5   | ?          | Not used                           | Fixed Disk       |
| 6   | Timer      | Software timer                     | Diskette         |
| 7   | Soft Timer | Error on commo data link           | Printer          |

[Memory map]
| Start Address | Function                                              | 
| ------------- | ----------------------------------------------------- | 
| 0             | 256 KB RAM on System Board                            | 
| 40000h        | 128 KB Expansion RAM Card | \                         | 
| 60000h        | 128 KB Expansion RAM Card | 384 KB bank-switch memory | 
| 80000h        | 128 KB Expansion RAM Card | /                         | 
| A0000h        | Video RAM (Font 16: 144 KB, Font 24: 256 KB)          | 
| E0000h        | 4 KB Code/Attribute Buffer                            | 
| E8000h        | 512B Hard Disk Control Local Memory (not implemented) | 
| F0000h        | Kanji Font Card                                       | 
| F8000h        | 32 KB IPL ROM                                         | 
| FC000h        | 16 KB IPL ROM                                         | 
*/

static void
epoch_out(uint16_t addr, uint16_t val, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    epoch_iolog("%04X:%04X epoch Out addr %03X val %02X\n", cs >> 4, cpu_state.pc, addr, val);
    switch (addr) {
        case LC_INDEX:
            epoch->crtcaddr = val;
            break;
        case LC_DATA:
            if (epoch->crtioenabled == 0)
                return;
            /* Only the 3477-S's register walk goes past the 0x1F file. */
            if (!epoch_is_3477 && (epoch->crtcaddr > 0x1f))
                return;
            if (!(epoch->crtcaddr == LC_CURSOR_LOC_HIGH || epoch->crtcaddr == LC_CURSOR_LOC_LOWJ))
                epoch_iolog("%04X:%04X epoch Out addr %03X idx %02X val %02X (%d)\n", cs >> 4, cpu_state.pc, addr, epoch->crtcaddr, val, val);
            if (!(epoch->crtc[epoch->crtcaddr] ^ val))
                return;
            // switch (epoch->crtcaddr) {
            //     // case LC_CRTC_OVERFLOW:
            //     //     // return;
            //     //     break;
            //     case LC_MAXIMUM_SCAN_LINE:
            //         // if (!(epoch->ioctl[LS_MODE] & 0x01)) /* 16 or 256 color graphics mode */
            //         //     val = 0;
            //         break;
            //     // case LC_VERTICAL_TOTALJ:      /* Vertical Total */
            //     //     break;
            // }
            switch (epoch->crtcaddr) {
                case LC_START_ADDRESS_HIGH:
                case LC_CURSOR_LOC_HIGH:
                case LC_LIGHT_PEN_HIGH:
                    val &= 0x3F; /* this is required for the IPL BAT test */
                    break;
            }
            epoch->crtc[epoch->crtcaddr] = val;
            switch (epoch->crtcaddr) {
                case LC_HORIZONTAL_DISPLAYED:
                case LC_VERTICAL_DISPLAYED:
                case LC_MAXIMUM_SCAN_LINE:
                case LC_START_ADDRESS_HIGH:
                case LC_START_ADDRESS_LOW:
                    epoch->fullchange = 3;
                    epoch_recalctimings(epoch);
                    break;
                default:
                    break;
            }
            break;
        case LS_ENABLE:
            // mem_mapping_disable(&epoch->paritymap);
            epoch->crtioenabled = 1;
            break;
        case LS_DISABLE:
            epoch->crtioenabled = 0;
            // mem_mapping_enable(&epoch->paritymap);
            break;
        case LS_MODE:
            /* Bit 3: Video output enable, Bit 1: Graphic mode (switch 16 / 9 bit word in Font 16 system) */
            epoch->crtmode = val;
            epoch->plane_font = 0;
            epoch_recalctimings(epoch);
            // epoch->attrff ^= 1;
            break;
        // case LV_PORT:
        //     // epoch_iolog("epoch Out addr %03X val %02X ff %d %04X:%04X\n", addr, val, epoch->attrff,cs >> 4, cpu_state.pc);
        //     if (!epoch->attrff) {
        //         epoch->attraddr = val & 0x3f;
        //         if ((val & 0x20) != (epoch->attr_palette_enable & 0x20)) {
        //             epoch->fullchange          = 3;
        //             epoch->attr_palette_enable = val & 0x20;
        //             epoch_recalctimings(epoch);
        //         }
        //         // epoch_iolog("set attraddr: %X\n", epoch->attraddr);
        //     } else {
        //         if ((epoch->attraddr == LV_PANNING) && (epoch->attrc[LV_PANNING] != val))
        //             epoch->fullchange = changeframecount;
        //         if (epoch->attrc[epoch->attraddr & 0x3f] != val)
        //             epoch_iolog("attr changed %x: %x -> %x\n", epoch->attraddr & 0x3f, epoch->attrc[epoch->attraddr & 0x3f], val);
        //         epoch->attrc[epoch->attraddr & 0x3f] = val;
        //         // epoch_iolog("set attrc %x: %x\n", epoch->attraddr & 31, val);
        //         if (epoch->attraddr < 16)
        //             epoch->fullchange = changeframecount;
        //         if (epoch->attraddr == LV_MODE_CONTROL || epoch->attraddr < 0x10) {
        //             for (uint8_t c = 0; c < 16; c++) {
        //                 // if (epoch->attrc[LV_MODE_CONTROL] & 0x80)
        //                 //     epoch->egapal[c] = epoch->attrc[c] & 0xf;
        //                 // else
        //                 //     epoch->egapal[c] = epoch->attrc[c] & 0x3f;
        //             }
        //         }
        //         switch (epoch->attraddr) {
        //             case LV_COLOR_PLANE_ENAB:
        //                 if ((val & 0xff) != epoch->plane_mask)
        //                     epoch->fullchange = changeframecount;
        //                 epoch->plane_mask = val & 0xff;
        //                 break;
        //             case LV_CURSOR_CONTROL:
        //                 switch (val & 0x18) {
        //                     case 0x08: /* fast blink */
        //                         epoch->blinkconf = 0x10;
        //                         break;
        //                     case 0x18: /* slow blink */
        //                         epoch->blinkconf = 0x20;
        //                         break;
        //                     default: /* no blink */
        //                         epoch->blinkconf = 0xff;
        //                         break;
        //                 }
        //                 break;
        //             case LV_MODE_CONTROL:
        //             case LV_ATTRIBUTE_CNTL:
        //             case LV_COMPATIBILITY:
        //                 epoch_recalctimings(epoch);
        //                 break;
        //             default:
        //                 break;
        //         }
        //     }
        //     epoch->attrff ^= 1;
        //     break;
        // case LV_PORT+1:
        //     /* VZ Editor's CURSOR.COM writes data via this port */
        //     epoch->attrc[epoch->attraddr & 0x3f] = val;
        //     break;
        default:
            // epoch_iolog("epoch? Out addr %03X val %02X\n", addr, val);
            break;
    }
}

static uint16_t
epoch_in(uint16_t addr, void *priv)
{
    epoch_t   *epoch  = (epoch_t *) priv;
    uint16_t temp = 0xff;

    switch (addr) {
        case LC_INDEX:
            temp = epoch->crtcaddr;
            break;
        case LC_DATA:
            if (epoch->crtioenabled == 0)
                return EPOCH_INVALIDACCESS16;
            /* Only the 3477-S's register walk goes past the 0x1F file. */
            if (!epoch_is_3477 && (epoch->crtcaddr > 0x1f))
                return EPOCH_INVALIDACCESS16;
            temp = epoch->crtc[epoch->crtcaddr];
            break;
        // case LV_PORT:
        //     temp = epoch->attraddr | epoch->attr_palette_enable;
        //     break;
        // case LV_PORT + 1:
        //     switch (epoch->attraddr) {
        //         case LV_RAS_STATUS_VIDEO: /* this maybe equivalent to 3ba / 3da ISR1 */
        //             if (epoch->cgastat & 0x01)
        //                 epoch->cgastat &= ~0x30;
        //             else
        //                 epoch->cgastat ^= 0x30; /* toggle */
        //             if (epoch->cgastat & 0x08)
        //                 epoch->cgastat &= ~0x08;
        //             else
        //                 epoch->cgastat ^= 0x08; /* toggle */
        //             temp = epoch->cgastat;
        //             break;
        //         case LV_IDENTIFICATION:
        //             temp = 0x28;
        //             break;
        //         default:
        //             temp = epoch->attrc[epoch->attraddr];
        //             break;
        //     }
        //     // epoch_iolog("epoch In %04X(%02X) %04X %04X:%04X\n", addr, epoch->attraddr, temp, cs >> 4, cpu_state.pc);
        //     epoch->attrff = 0; /* reset flipflop (VGA does not reset flipflop) */
        //     break;
        case LS_MONSENSE:
            /* 3DAh bit 7 reads clear only while the video output is enabled
               (mode register bit 3 clear) and the cursor is on. It probably
               probes the CUDISP pin of HD46505 video controller. But,
               on the real 5551-M, it's not affected by the cursor configuration,
               and toggles every 16 frames while the video output is enabled.

               Bit 6 is the vertical blanking flag (clear while blanking).
               The 5535-M's IPL relies on both: it polls bit 7
               while the output is off, writes mode 0 (F8436), polls again
               and requires it clear with AH non-zero, then runs two bit 6
               handshakes (F8456/F8464). The 3477-S checks that the video
               output toggles: with the mode register at 0x04 it requires
               two consecutive reads to be complements in bits 4-6,
               so those bits need to flip on every 3DAh read. */
            if (epoch_is_3477 && (epoch->crtmode == 0x04)) {
                epoch->cgastat ^= 0x30;
                epoch->cgastat ^= 0x08;
            }
            temp = 0xff;
            if (!(epoch->crtmode & 0x08) && (epoch->blink & 0x10)) /* toggle every 16 frames */
                temp &= 0x7f;
            if (epoch_is_3477 || epoch_is_5535) {
                if (!(epoch->cgastat & 8))
                    temp &= ~0x40;     /* vertical blanking */
            }
            if (epoch_is_3477) {
                if (epoch->cgastat & 0x10)
                    temp &= ~0x10;
                if (epoch->cgastat & 0x20)
                    temp &= ~0x20;
            }
            temp |= 0x01; /* monitor mono or !color */
            // temp &= 0xfe; /* color */
            break;
        }
    if (addr != LS_MONSENSE)
        epoch_iolog("%04X:%04X epoch In %04X %04X\n", cs >> 4, cpu_state.pc, addr, temp);
    return temp;
}
/*
 * Write I/O
 * out b(idx), out b(data), out b(data)
 * out b(idx), out w(data)
 * out b(idx), out w(data), out b(data)
 *             out w(idx)
 * Read I/O
 * out b(idx), in b(data)
 * out b(idx), in b, in b(data)
 * out b(idx), in w(data)
 */
static void
epoch_outb(uint16_t addr, uint8_t val, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    // epoch_iolog("%04X:%04X epoch Outb addr %03X val %02X es:di=%x:%x ds:si=%x:%x\n", cs >> 4, cpu_state.pc, addr, val, ES, DI, DS, SI);
    epoch->inflipflop = 0;
    switch (addr) {
        // case LS_DATA:
        // case LF_DATA:
        case LC_DATA:
            if (epoch->outflipflop) {
                /* out b(idx), out b(data), out b(data) */
                epoch->iolatch |= (uint16_t) val << 8;
                epoch->outflipflop = 0;
            } else { //
                epoch->iolatch     = val;
                epoch->outflipflop = 1;
            }
            break;
        // case LS_INDEX:
        // case LF_INDEX:
        case LC_INDEX:
        default:
            epoch->iolatch     = val;
            epoch->outflipflop = 0;
            break;
    }
    epoch_out(addr, epoch->iolatch, epoch);
}
static void
epoch_outw(uint16_t addr, uint16_t val, void *priv)
{
    epoch_iolog("epoch Outw addr %03X val %04X\n", addr, val);
    epoch_t *epoch      = (epoch_t *) priv;
    epoch->inflipflop = 0;
    switch (addr) {
        // case LS_INDEX:
        // case LF_INDEX:
        case LC_INDEX:
        // case LG_INDEX:
            epoch_out(addr, val & 0xff, epoch);
            epoch->iolatch = val >> 8;
            epoch_out(addr + 1, epoch->iolatch, epoch);
            epoch->outflipflop = 1;
            break;
        // case LV_PORT:
        //     // epoch->attrff = 0;
        //     epoch_out(addr, val & 0xff, epoch);
        //     epoch_out(addr, val >> 8, epoch);
        //     epoch->outflipflop = 0;
        //     break;
        // case LS_DATA:
        // case LF_DATA:
        case LC_DATA:
        // case LG_DATA:
        default:
            epoch_out(addr, val, epoch);
            epoch->outflipflop = 0;
            break;
    }
}
static uint8_t
epoch_inb(uint16_t addr, void *priv)
{
    uint8_t temp;
    epoch_t  *epoch      = (epoch_t *) priv;
    epoch->outflipflop = 0;
    switch (addr) {
        case LC_DATA:
            if (epoch->inflipflop) {
                /* out b(idx), in b(low data), in b(high data) */
                temp            = epoch->iolatch >> 8;
                epoch->inflipflop = 0;
            } else { //
                epoch->iolatch    = epoch_in(addr, epoch);
                temp            = epoch->iolatch & 0xff;
                epoch->inflipflop = 1;
            }
            break;
        // case LS_INDEX:
        // case LF_INDEX:
        case LC_INDEX:
        // case LS_DATA:
        // case LF_DATA:
        default:
            temp            = epoch_in(addr, epoch) & 0xff;
            epoch->inflipflop = 0;
            break;
    }
    // epoch_iolog("epoch Inb %04X %02X %04X:%04X\n", addr, temp, cs >> 4, cpu_state.pc);
    return temp;
}
static uint16_t
epoch_inw(uint16_t addr, void *priv)
{
    uint16_t temp;
    epoch_t *epoch       = (epoch_t *) priv;
    epoch->inflipflop  = 0;
    epoch->outflipflop = 0;
    temp = epoch_in(addr, epoch);
    epoch_iolog("epoch Inw addr %03X val %04X\n", addr, temp);
    return temp;
}

/* The 3477-S decodes the CRTC block at 0x2D0 as well, and its ROS polls 0x2DA
   there for an adapter-ready bit (bit 6 clear).  It must not be a plain alias
   of 0x3DA, whose bits 4-6 flip once per read during the display test. */
static uint8_t
epoch_mirror_inb(uint16_t port, void *priv)
{
    if (port == 0x2DA)
        return 0x3f;
    return epoch_inb((uint16_t) (port + 0x100), priv);
}

static uint16_t
epoch_mirror_inw(uint16_t port, void *priv)
{
    return epoch_inw((uint16_t) (port + 0x100), priv);
}

static void
epoch_mirror_outb(uint16_t port, uint8_t val, void *priv)
{
    epoch_outb((uint16_t) (port + 0x100), val, priv);
}

static void
epoch_mirror_outw(uint16_t port, uint16_t val, void *priv)
{
    epoch_outw((uint16_t) (port + 0x100), val, priv);
}

/* Return a memory address for 9-bit word access */
static uint32_t
getaddr_9bitword(int32_t addr)
{
            int32_t bit9addr = addr;
            if (bit9addr & 2)
                bit9addr--;
            if (bit9addr & 0x20000)
                bit9addr += 2;
            bit9addr &= 0x1ffff;
            return bit9addr;
}

/* One scanline of a DBCS glyph out of video memory: two 9-dot halves, the 9th
   dot of each taken from the plane at 0x20000.  This is the layout the kanji
   card fills in (18 dots wide, the glyph itself sitting on columns 1-16). */
static uint32_t
getfont_ps55dbcs_vram(epoch_t *epoch, int32_t code, int32_t line)
{
    uint32_t font = 0;

    code *= 0x80;
    code += line * 4;
    if (epoch->font24) { /* Font 24 (2 x 13 x 29) */
        font = epoch->vram[code];
        font <<= 8;
        code++;
        font |= epoch->vram[code];
        font <<= 8;
        code++;
        font |= epoch->vram[code];
        font <<= 8;
        code++;
        font |= epoch->vram[code];
    } else { /* Font 16 (2 x 9 x 21) */
        int32_t bit9addr = getaddr_9bitword(code);
        int bitnum = bit9addr & 7;
        bit9addr >>= 3;
        bit9addr += 0x20000; /* real: C0000h */
        /* The card is filled through 9-bit word addressing, so the data bytes
           must be translated the same way the guest's writes were. */
        font = epoch->vram[getaddr_9bitword(code)];
        font <<= 8;
        font |= (epoch->vram[bit9addr] << (7 - bitnum)) & 0x80; /* get 9th bit */
        font <<= 8;
        code++;
        font |= epoch->vram[getaddr_9bitword(code)];
        font <<= 8;
        bitnum = getaddr_9bitword(code) & 0x7;
        font |= (epoch->vram[bit9addr] << (7 - bitnum)) & 0x80; /* get 9th bit */
    }
    return font;
}

/* Get font pattern in a line */
static uint32_t
getfont_ps55dbcs(int32_t code, int32_t line, int card, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;

    if (epoch_is_3477 && epoch->font24) {
        /* The 3477 puts a 14-bit glyph number in the cell; bit 14 asks for
           right half of the 32-dot row. The high byte's bit 7 selected the
           source: clear means the generator image in the A0000 plane (the
           IPL's chart and AZVUFNT's canvas), set means the font card. */
        int      right = (code & 0x4000) != 0;
        uint32_t g     = (uint32_t) code & 0x3fff;
        uint32_t o;

        if (line >= 32)
            return 0;
        if (!card && epoch->plane_font && (g < 55)) {
            uint16_t w;

            o = (g * 0x80) + ((uint32_t) line * 4);
            w = (uint16_t) epoch->vram[o + (right ? 2 : 0)]
              | ((uint16_t) epoch->vram[o + (right ? 3 : 1)] << 8);
            w = (uint16_t) (((w & 0x00ff) << 8) | ((w & 0xf800) >> 8));
            return (uint32_t) w << 16;
        }
        if (epoch->fontcard_rom == NULL)
            return 0;
        o = (g * 0x80) + ((uint32_t) line * 4);
        if (o + 4 > epoch->fontcard_rom_size)
            return 0;
        uint16_t w = (epoch->fontcard_rom[o + (right ? 2 : 0)] << 8)
                   | epoch->fontcard_rom[o + (right ? 3 : 1)];
        return (uint32_t) w << 16;
    }

    if (code < 1536)
        return getfont_ps55dbcs_vram(epoch, code, line);
    return EPOCH_INVALIDACCESS32;
}

/* Get the foreground color from the attribute byte */
static uint8_t
getPS55ForeColor(uint8_t attr, epoch_t *epoch)
{
    uint8_t foreground = ~attr & 0x08; /* 0000 1000 */
    foreground <<= 2;                  /* 0010 0000 */
    foreground |= ~attr & 0xc0;        /* 1110 0000 */
    foreground >>= 4;                  /* 0000 1110 */
    // if (epoch->attrc[LV_PAS_STATUS_CNTRL] & 0x40)
    //     foreground |= 0x01; /* bright color palette */
    return foreground;
}

static void
epoch_render_blank(epoch_t *epoch)
{
    int x, xx;

    if (epoch->firstline_draw == 2000)
        epoch->firstline_draw = epoch->displine;
    epoch->lastline_draw = epoch->displine;

    for (x = 0; x < epoch->hdisp + epoch->scrollcache; x++) {
        for (xx = 0; xx < epoch->char_width; xx++)
            ((uint32_t *) epoch->monitor->target_buffer->line[epoch->displine])[(x * epoch->char_width) + xx] = 0;
    }
}
/* Display Adapter Mode 8, E Drawing */
static void
epoch_render_text(epoch_t *epoch)
{
    /* Refresh a "what is on screen right now" pair every few frames, so the
       state behind a problem screen can be picked up at any time. */
    if (epoch->firstline_draw == 2000)
        epoch->firstline_draw = epoch->displine;
    epoch->lastline_draw = epoch->displine;

    if (epoch->fullchange) {
        int       offset = (8 - epoch->scrollcache) + 24;
        uint32_t *p      = &((uint32_t *) epoch->monitor->target_buffer->line[epoch->displine])[offset];
        int       x;
        int       drawcursor;
        uint8_t   chr, attr;
        int       fg, bg;
        uint32_t  chr_dbcs;
        int       underscore_y = (epoch->font24) ? 28 : 20;
        int       chr_wide = 0;
        int       chr_card = 0;
        // int       colormode = ((epoch->attrc[LV_PAS_STATUS_CNTRL] & 0x80) == 0x80);
        int       colormode = 0;
        // epoch_log("displ: %x, first: %x, epochma: %x, epochsc: %x\n", 
        //     epoch->displine , epoch->firstline_draw, epoch->memaddr, epoch->scanline);
        for (x = 0; x < epoch->hdisp; x += epoch->char_width) {
            chr  = epoch->cram[(epoch->memaddr) & EPOCH_MASK_CRAM];
            attr = epoch->cram[(epoch->memaddr + 1) & EPOCH_MASK_CRAM];
            // if(chr!=0x20) epoch_log("chr: %x, attr: %x    ", chr, attr);
            if (colormode) /* IO 3E8h, Index 1Dh */
            {                                           /* --Parse attribute byte in color mode-- */
                bg = 0;                                 /* bg color is always black (the only way to change background color is programming PAL) */
                fg = getPS55ForeColor(attr, epoch);
                if (attr & 0x04) { /* reverse 0000 0100 */
                    bg = fg;
                    fg = 0;
                }
            } else { /* --Parse attribute byte in monochrome mode-- */
                if (attr & 0x08)
                    fg = 3; /* Highlight 0000 1000 */
                else
                    fg = 2;
                bg = 0;              /* Background is always color #0 (default is black) */
                if (!(~attr & 0xCC)) /* Invisible 11xx 11xx -> 00xx 00xx  */
                {
                    fg = bg;
                    attr &= 0x33; /* disable blinkking, underscore, highlight and reverse */
                }
                if (attr & 0x04) { /* reverse 0000 0100 */
                    bg = fg;
                    fg = 0;
                }
                /* Blinking 1000 0000 */
                fg = ((epoch->blink & 0x20) || (!(attr & 0x80))) ? fg : bg;
                // if(chr!=0x20) epoch_log("chr: %x, %x, %x, %x, %x    ", chr, attr, fg, epoch->egapal[fg], epoch->pallook[epoch->egapal[fg]]);
            }
            /* Draw character */
            for (uint32_t n = 0; n < epoch->char_width; n++)
                p[n] = epoch->pallook[epoch->egapal[bg]]; /* draw blank */
            /*  SBCS or DBCS left half */
            if (chr_wide == 0) {
                /* Bit 0 of a cell's own attribute marks a wide character; the
                   right half is consumed by chr_wide, never re-detected.  The
                   high byte of the glyph number carries the source: bit 7 set
                   means the font card, clear means the generator image in the
                   A0000 plane. */
                if (attr & 0x01) {
                    chr_wide = 1;
                    chr_card = (epoch->cram[(epoch->memaddr + 2) & EPOCH_MASK_CRAM] & 0x80) != 0;
                }
                // chr_wide = 0;
                /* Stay drawing If the char code is DBCS and not at last column. */
                if (chr_wide) {
                    if (epoch_is_3477 && epoch->font24) {
                        /* The glyph number is split as [low at +0] and
                           [high-0x80 at +2]; verified against the IME's
                           "英数 半角" status line. */
                        chr_dbcs = ((uint32_t) (epoch->cram[(epoch->memaddr + 2) & EPOCH_MASK_CRAM] & 0x7f) << 8)
                                 | chr;
                    } else {
                        /* Get high DBCS code from the next video address */
                        chr_dbcs = epoch->cram[(epoch->memaddr + 2) & EPOCH_MASK_CRAM];
                        chr_dbcs <<= 8;
                        chr_dbcs |= chr;
                    }
                    /* Get the font pattern */
                    uint32_t font = getfont_ps55dbcs(chr_dbcs, epoch->scanline, chr_card, epoch);
                    /* Draw 13 dots */
                    for (uint32_t n = 0; n < epoch->char_width; n++) {
                        p[n] = epoch->pallook[epoch->egapal[(font & 0x80000000) ? fg : bg]];
                        font <<= 1;
                    }
                } else {
                    /* the char code is SBCS (ANK) */
                    uint32_t fontbase;
                    uint16_t font;
                    if (epoch_is_3477 && epoch->font24) {
                        /* The IPL draws text from the auxiliary font in the
                           generator banks: 64-byte cells (16 dots x 32 rows).
                           A bank starts with a blank lead-in, then the glyph
                           table begins at +0x48; the +0x4848 base below is
                           where the ASCII digits and letters line up for
                           the IPL's character codes. */
                        font = 0;
                        if ((attr & 0x02) && (chr >= 0xc0)
                            && ((chr & 0x7f) >= 0x21) && ((chr & 0x7f) <= 0x7e)) {
                            /* User font (the 0xEC box and DIAG's C4/C5 clock):
                               codes 0xC0 and up come from the auxiliary
                               generator's other table, 0x2000 below the
                               ANK one; bit 7 is the map selector, not an
                               index bit. Rows outside the 21-line cell stay
                               blank instead of falling through to the card. */
                            int grow = epoch->scanline - 5;

                            if ((grow >= 0) && (grow < 32)) {
                                uint32_t g = ((uint32_t) epoch->genbank << 15) + 0x2848
                                           + ((uint32_t) ((chr & 0x7f) - 0x21) * 0x40)
                                           + ((uint32_t) grow * 2);
                                font = (uint16_t) ((epoch->gen[g] << 8) | epoch->gen[g + 1]);
                            }
                        } else if ((attr & 0x02) && (epoch->fontcard_rom != NULL)
                            && (epoch->scanline < 32)) {
                            /* 0x80-0xBF stay on the 24-dot card glyphs:
                               the IPL banner and DIAG's solid box need
                               the full-cell blocks there. */
                            uint32_t f = (epoch->fontcard_page << 15)
                                       + ((uint32_t) chr * 0x80)
                                       + ((uint32_t) epoch->scanline * 4);
                            if (f + 1 < epoch->fontcard_rom_size) {
                                font = epoch->fontcard_rom[f];
                                font <<= 8;
                                font |= epoch->fontcard_rom[f + 1];
                            }
                        } else if ((chr >= 0x21) && (chr <= 0x7e)
                                   && ((epoch->scanline - 5) >= 0)
                                   && ((epoch->scanline - 5) < 32)) {
                            /* Centre the 22-row auxiliary glyph in the 32-row
                               cell instead of drawing it at the top. */
                            uint32_t grow = (uint32_t) (epoch->scanline - 5);
                            uint32_t g = ((uint32_t) epoch->genbank << 15) + 0x4848
                                       + ((uint32_t) (chr - 0x21) * 0x40)
                                       + (grow * 2);
                            font = (uint16_t) ((epoch->gen[g] << 8) | epoch->gen[g + 1]);
                        }
                    } else if (epoch->font24) {
                        if (attr & 0x02) /* second map of SBCS font */
                            fontbase = EPOCH_VRAM_SBEX;
                        else
                            fontbase = EPOCH_VRAM_SBCS;
                        font = epoch->vram[fontbase + chr * 0x80 + epoch->scanline * 4 + 2]; /* w13xh29 font */
                        font <<= 8;
                        font |= epoch->vram[fontbase + chr * 0x80 + epoch->scanline * 4 + 3];
                    } else {
                        if (attr & 0x02) /* second map of SBCS font */
                            fontbase = EPOCH_VRAM_SBEX;
                        else
                            fontbase = EPOCH_VRAM_SBCS;
                        uint32_t bitnum, bit9addr;
                        fontbase += chr * 0x80 + epoch->scanline * 4;
                        bit9addr = getaddr_9bitword(fontbase);
                        bitnum   = bit9addr & 7;
                        bit9addr >>= 3;
                        bit9addr += 0x20000; /* real: C0000h */

                        fontbase &= 0x1ffff;
                        font = epoch->vram[fontbase + 2]; /* w9xh21 font */
                        font <<= 8;
                        font |= (epoch->vram[bit9addr] << (7 - bitnum)) & 0x80;
                        // if(chr!=0x20) epoch_log("faddr: %x, scline: %x, chr: %x, font: %x    ", fontbase + chr * 0x80 + epoch->scanline * 4, epoch->scanline, chr, font);
                    }
                    // if(chr!=0x20) epoch_log("memaddr: %x, scanline: %x, chr: %x, font: %x    ", epoch->memaddr, epoch->scanline, chr, font);
                    /* Draw 13 dots */
                    for (uint32_t n = 0; n < epoch->char_width; n++) {
                        p[n] = epoch->pallook[epoch->egapal[(font & 0x8000) ? fg : bg]];
                        font <<= 1;
                    }
                }
            }
            /* right half of DBCS */
            else {
                int is3477dbcs = (epoch_is_3477 && epoch->font24);
                uint32_t font = getfont_ps55dbcs(is3477dbcs ? (chr_dbcs | 0x4000) : chr_dbcs,
                                                 epoch->scanline, chr_card, epoch);
                /* Draw 13 dots */
                for (uint32_t n = 0; n < epoch->char_width; n++) {
                    p[n] = epoch->pallook[epoch->egapal[(font & (is3477dbcs ? 0x80000000u : 0x8000)) ? fg : bg]];
                    font <<= 1;
                }
                chr_wide = 0;
                chr_card = 0;
            }
            /* Line 28 (Underscore) Note: Draw this first to display blink + vertical + underline correctly. */
            if (epoch->scanline == underscore_y && attr & 0x40 && !colormode) { /* Underscore only in monochrome mode */
                for (uint32_t n = 0; n < epoch->char_width; n++)
                    p[n] = epoch->pallook[epoch->egapal[fg]]; /* under line (white) */
            }
            /* Column 1 (Vertical Line) */
            if (attr & 0x10) {
                p[0] = epoch->pallook[epoch->egapal[2]]; /* vertical line (white) */
            }
            if (epoch->scanline == 0 && attr & 0x20) { /* HGrid */
                for (uint32_t n = 0; n < epoch->char_width; n++)
                    p[n] = epoch->pallook[epoch->egapal[2]]; /* horizontal line (white) */
            }
            /* Drawing text cursor */
            drawcursor = ((epoch->memaddr == epoch->cursoraddr) && epoch->cursorvisible && epoch->cursoron);
            if (drawcursor) {
                // int cursorwidth = (epoch->crtc[LC_COMPATIBILITY] & 0x20 ? 26 : 13);
                int cursorwidth = epoch->char_width;
                int cursorcolor = 2; /* Choose color 2 if mode 8 */
                fg              = ((attr & 0x08) ? 3 : 2);
                bg              = 0;
                if (attr & 0x04) { /* Color 0 if reverse */
                    bg = fg;
                    fg = 0;
                }
                for (uint32_t n = 0; n < cursorwidth; n++)
                    if (p[n] == epoch->pallook[epoch->egapal[cursorcolor]] || epoch->egapal[bg] == epoch->egapal[cursorcolor])
                        p[n] = (p[n] == epoch->pallook[epoch->egapal[bg]]) ? epoch->pallook[epoch->egapal[fg]] : epoch->pallook[epoch->egapal[bg]];
                    else
                        p[n] = (p[n] == epoch->pallook[epoch->egapal[bg]]) ? epoch->pallook[epoch->egapal[cursorcolor]] : p[n];
            }
            epoch->memaddr += 2;
            p += epoch->char_width;
        }
    }
}

static void
epoch_render_color_4bpp(epoch_t *epoch)
{
    // int changed_offset = epoch->memaddr >> 9;
    // epoch_log("memaddr %x cf %x\n", epoch->memaddr, changed_offset);
    // epoch->plane_mask &= 1; /*safety */

    // if (epoch->changedvram[changed_offset] || epoch->changedvram[changed_offset + 1] || epoch->fullchange) {
        int       x;
        int       offset = (8 - epoch->scrollcache) + 24;
        uint32_t *p      = &((uint32_t *) epoch->monitor->target_buffer->line[epoch->displine])[offset];

        if (epoch->firstline_draw == 2000)
            epoch->firstline_draw = epoch->displine;
        epoch->lastline_draw = epoch->displine;
        // epoch_log("d %X\n", epoch->memaddr);
        int readvaddr = (epoch->memaddr * 8) + (epoch->scanline * 128);
        for (x = 0; x <= epoch->hdisp; x += 8) /* hdisp = 1024 */
        {
            uint8_t edat[8];
            uint8_t dat;

            /* get 8 pixels from vram */
            readvaddr &= epoch->vram_display_mask;
            *(uint8_t *) (&edat[0]) = *(uint8_t *) (&epoch->vram[readvaddr]);
            readvaddr += 1;

            dat  = ((edat[0] >> 7) & 1);
            p[0] = epoch->pallook[epoch->egapal[dat]];
            dat  = ((edat[0] >> 6) & 1);
            p[1] = epoch->pallook[epoch->egapal[dat]];
            dat  = ((edat[0] >> 5) & 1);
            p[2] = epoch->pallook[epoch->egapal[dat]];
            dat  = ((edat[0] >> 4) & 1);
            p[3] = epoch->pallook[epoch->egapal[dat]];
            dat  = ((edat[0] >> 3) & 1);
            p[4] = epoch->pallook[epoch->egapal[dat]];
            dat  = ((edat[0] >> 2) & 1);
            p[5] = epoch->pallook[epoch->egapal[dat]];
            dat  = ((edat[0] >> 1) & 1);
            p[6] = epoch->pallook[epoch->egapal[dat]];
            dat  = ((edat[0] >> 0) & 1);
            p[7] = epoch->pallook[epoch->egapal[dat]];
            p += 8;
        }
}

/*
    INT 10h video modes supported in DOS K3.44.
    Mode        Type    Colors  Text    Base Address    PELs        Render
    2           A/N     3       80 x 25 E0000h          1040 x 725* text
    8           A/N/K   3       80 x 25 E0000h          1040 x 725* text
    9           APA     2       80 x 25 A0000h          720 x 512   color_4bpp
    Ah          APA     2       78 x 25 A0000h          1024 x 768  color_4bpp
    Bh          APA     16      40 x 25 A0000h          360 x 512   n/a
    Ch          APA     16      80 x 25 A0000h          720 x 512   n/a
    Dh          APA     16      78 x 25 A0000h          1024 x 768  n/a
    Eh          A/N/K   16      80 x 25 E0000h          1040 x 725* n/a
                                        (* 720 x 525 in the Font 16 system.)
*/
static void
epoch_recalctimings(epoch_t *epoch)
{
    double crtcconst;
    double _dispontime, _dispofftime, disptime;
    
    epoch->vblankstart = epoch->crtc[LC_VERTICAL_TOTAL] & 0x7f;
    epoch->dispend     = epoch->crtc[LC_VERTICAL_DISPLAYED] & 0x7f;
    epoch->vsyncstart  = epoch->crtc[LC_V_SYNC_POSITION] & 0x7f;
    epoch->vblankstart += 1;
    epoch->vtotal      =  epoch->vblankstart + (epoch->crtc[LC_V_TOTAL_ADJUST] & 0x1f);
    epoch->hdisp       = epoch->crtc[LC_HORIZONTAL_DISPLAYED] & 0xff;

    // epoch->hdisp -= epoch->crtc[LC_START_H_DISPLAY_ENAB];
    // epoch->dispend -= epoch->crtc[LC_START_V_DISPLAY_ENAB];
    //epoch_log("Dispend %d\n", epoch->dispend);
    // epoch->vsyncstart += 1;
    //epoch->vtotal += 1;

    epoch->htotal = epoch->crtc[LC_HORIZONTAL_TOTAL] & 0xff;
    epoch->htotal += 1;

    // epoch->rowoffset = epoch->crtc[LC_OFFSET]; /* number of bytes in a scanline */
    epoch->rowoffset = epoch->crtc[LC_HORIZONTAL_DISPLAYED] & 0xff;

    epoch->clock = epoch->epochconst;

    if (epoch->vtotal == 0)
        epoch->vtotal = epoch->vsyncstart = epoch->vblankstart = 32;
    if (epoch->htotal == 0)
        epoch->htotal = epoch->dispend = epoch->hdisp = 64;
    if (epoch->rowoffset == 0)
        epoch->rowoffset = 64 * 2; /* To avoid causing a DBZ error */
        
    epoch->memaddr_latch = ((epoch->crtc[LC_START_ADDRESS_HIGH] & 0x3f) << 8) | epoch->crtc[LC_START_ADDRESS_LOW];

    epoch->ca_adj = 0;
    epoch->rowcount = epoch->crtc[LC_MAXIMUM_SCAN_LINE] & 0x1f;
    epoch->rowcount += 1;

    epoch->vtotal *= (epoch->rowcount + 1);
    epoch->dispend *= (epoch->rowcount + 1);
    epoch->vsyncstart *= (epoch->rowcount + 1);
    epoch->vblankstart *= (epoch->rowcount + 1);

    epoch->hdisp_time = epoch->hdisp;

    /* determine display mode */
    if (epoch->crtmode & 0x02) {
        if (epoch->font24) {
            epoch->hdisp *= 16;
            epoch->char_width = 16;
        } else {
            epoch->hdisp *= 12;
            epoch->char_width = 12;
        }
        /* PS/55 8-color */
        epoch_log("Set videomode to PS/55 4 bpp graphics.\n");
        epoch->render            = epoch_render_color_4bpp;
        epoch->vram_display_mask = EPOCH_MASK_A000;
    } else {
        /* PS/55 text(color/mono) */
        epoch_log("Set videomode to PS/55 Mode 8/E text.\n");
        epoch->render            = epoch_render_text;
        epoch->vram_display_mask = EPOCH_MASK_CRAM;
        if (epoch->font24) {
            epoch->hdisp *= 13;
            epoch->char_width = 13;
        } else {
            epoch->hdisp *= 9;
            epoch->char_width = 9;
        }
    }
    if (epoch->crtmode & 0x08)
        epoch->render = epoch_render_blank;

    if (epoch->vblankstart < epoch->vsyncstart)
        epoch->vsyncstart = epoch->vblankstart;
    if (epoch->vsyncstart < epoch->dispend)
        epoch->dispend = epoch->vsyncstart;

    /* The 3477-S's 24-dot text mode programs one more row than the text plane
       holds (25 rows of 80 cells), so the last row would alias row 0; the
       monitor does not show that row. */
    if (epoch_is_3477 && !(epoch->crtmode & 0x02) && epoch->font24) {
        int rows = (EPOCH_SIZE_CRAM / 2) / 80;

        if (epoch->dispend > (rows * (epoch->rowcount + 1)))
            epoch->dispend = rows * (epoch->rowcount + 1);
    }

    crtcconst = epoch->clock * epoch->char_width;

    disptime    = epoch->htotal;
    _dispontime = epoch->hdisp_time;

    epoch_log("Disptime %f dispontime %f hdisp %i\n", disptime, _dispontime, epoch->hdisp);

    _dispofftime = disptime - _dispontime;
    _dispontime *= crtcconst;
    _dispofftime *= crtcconst;

    epoch->dispontime  = (uint64_t) _dispontime;
    epoch->dispofftime = (uint64_t) _dispofftime;
    if (epoch->dispontime < TIMER_USEC)
        epoch->dispontime = TIMER_USEC;
    if (epoch->dispofftime < TIMER_USEC)
        epoch->dispofftime = TIMER_USEC;
    epoch_log("epoch horiz display end %i vidclock %f htotal %i\n", epoch->hdisp, epoch->clock, epoch->htotal);
    epoch_log("epoch vert display end %i max row %i vsyncstart %i vtotal %i\n",epoch->dispend,epoch->rowcount,epoch->vsyncstart,epoch->vtotal);
    epoch_log("epoch dispon %lu dispoff %lu on(us) %f off(us) %f\n",epoch->dispontime, epoch->dispofftime, 
        (double)epoch->dispontime / (double)cpuclock /  (double) (1ULL << 32) * 1000000.0, 
        (double)epoch->dispofftime / (double)cpuclock /  (double) (1ULL << 32) * 1000000.0);
}

static void
epoch_doblit(int wx, int wy, epoch_t *epoch)
{
    /* The OSD can reset the screen size behind the driver's back; honour
       its resize request even when the mode itself has not changed. */
    if ((wx != epoch->monitor->mon_xsize) || (wy != epoch->monitor->mon_ysize) || video_force_resize_get_monitor(epoch->monitor)) {
        epoch->monitor->mon_xsize = wx;
        epoch->monitor->mon_ysize = wy;
        set_screen_size_monitor(epoch->monitor->mon_xsize, epoch->monitor->mon_ysize, epoch->monitor);
        if (video_force_resize_get_monitor(epoch->monitor))
            video_force_resize_set_monitor(0, epoch->monitor);
    }
    video_blit_memtoscreen_monitor(32, 0, epoch->monitor->mon_xsize, epoch->monitor->mon_ysize, epoch->monitor);
    frames++;

    epoch->monitor->mon_res_x = wx;
    epoch->monitor->mon_res_y = wy;
    epoch->monitor->mon_bpp   = 8;
}

static void
epoch_poll(void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    int    x;

    if (!epoch->linepos) {
        timer_advance_u64(&epoch->timer, epoch->dispofftime);
        
        epoch->cgastat |= 1;
        epoch->linepos = 1;

        if (epoch->dispon) {
            epoch->hdisp_on = 1;

            epoch->memaddr &= epoch->vram_display_mask;
            if (epoch->firstline == 2000) {
                epoch->firstline = epoch->displine;
                video_wait_for_buffer_monitor(epoch->monitor);
            }

            if ((epoch->displine ^ !epoch->oddeven) & 1)
                epoch->render(epoch);

            if (epoch->lastline < epoch->displine)
                epoch->lastline = epoch->displine;
        }

        // epoch_log("%03i %06X %06X\n", epoch->displine, epoch->memaddr,epoch->vram_display_mask);
        epoch->displine++;
        /* cgastat bit 3 backs 3DAh (bit 7 = display status, bit 6 = the vertical
           blanking flag). The IPLs poll that port before the CRTC is programmed,
           so the blanking is taken from the line counter rather than from the
           (still invalid) CRTC geometry: half of each 512-line window. */
        if (epoch->displine & 0x100)
            epoch->cgastat &= ~8;
        else
            epoch->cgastat |= 8;
        epoch->vslines++;
        if (epoch->displine > 2000)
            epoch->displine = 0;
    } else {
        // epoch_log("VC %i memaddr %05X\n", epoch->vc, epoch->memaddr);
        timer_advance_u64(&epoch->timer, epoch->dispontime);

        if (epoch->dispon)
            epoch->cgastat &= ~1;
        epoch->hdisp_on = 0;

        epoch->linepos = 0;
        if (epoch->scanline == (epoch->crtc[LC_CURSOR_ROW_END] & 0x1f))
            epoch->cursorvisible = 0;
        if (epoch->dispon) {
            if (epoch->scanline == epoch->rowcount) {
                epoch->linecountff = 0;
                epoch->scanline          = 0;

                epoch->memaddr_backup += (epoch->rowoffset << 1); /* interlace */
                epoch->memaddr_backup &= epoch->vram_display_mask;
                epoch->memaddr = epoch->memaddr_backup;
            } else {
                epoch->linecountff = 0;
                epoch->scanline++;
                epoch->scanline &= 0x1f;
                epoch->memaddr = epoch->memaddr_backup;
            }
        }

        epoch->vc++;
        epoch->vc &= 0x7ff;

        if (epoch->vc == epoch->dispend) {
            epoch->dispon = 0;
            if (!(epoch->crtmode & 0x02)) {                /* in text mode */
                switch (epoch->crtc[LC_CURSOR_ROW_START] & 0x60) {
                    case 0x20:
                        epoch->cursoron = 0;
                        break;
                    case 0x60:
                        epoch->cursoron = epoch->blink & 0x10;
                        break;
                    case 0x40:
                        epoch->cursoron = epoch->blink & 0x08;
                        break;
                    default:
                        epoch->cursoron = 1;
                        break;
                }
                if (!(epoch->blink & (0x08 - 1))) /* force redrawing for cursor and blink attribute */
                    epoch->fullchange = 3;
            }
            epoch->blink++;

            // for (x = 0; x <= (EPOCH_MASK_VRAMPLANE >> 9); x++) {
            //     if (epoch->changedvram[x])
            //         epoch->changedvram[x]--;
            // }
            // memset(changedvram,0,2048);  del
            if (epoch->fullchange) {
                epoch->fullchange--;
            }
        }
        if (epoch->vc == epoch->vsyncstart) {
            int wx, wy;
            // epoch_log("VC vsync  %i %i\n", epoch->firstline_draw, epoch->lastline_draw);
            epoch->dispon = 0;
            epoch->cgastat |= 8;
            x = epoch->hdisp;

            if (!epoch->oddeven)
                epoch->lastline++;
            if (epoch->oddeven)
                epoch->firstline--;

            wx = x;
            wy = epoch->lastline - epoch->firstline;
            
            epoch_doblit(wx, wy, epoch);

            epoch->firstline = 2000;
            epoch->lastline  = 0;

            epoch->firstline_draw = 2000;
            epoch->lastline_draw  = 0;

            epoch->oddeven ^= 1;

            epoch->vslines     = 0;

            epoch->memaddr
                = epoch->memaddr_backup = epoch->memaddr_latch << 1;
            epoch->cursoraddr = ((epoch->crtc[LC_CURSOR_LOC_HIGH] << 8) | epoch->crtc[LC_CURSOR_LOC_LOWJ]) + epoch->ca_adj;
            epoch->cursoraddr <<= 1;

            // epoch_log("Addr %08X vson %03X vsoff %01X\n",epoch->memaddr,epoch->vsyncstart,epoch->crtc[0x11]&0xF);
        }
        if (epoch->vc == epoch->vtotal) {
            // epoch_log("VC vtotal\n");
            // printf("Frame over at line %i %i  %i %i\n",displine,vc,epoch_vsyncstart,epoch_dispend);
            epoch->vc          = 0;
            epoch->scanline    = 0;
            epoch->dispon      = 1;
            epoch->displine    = 0;
            // epoch->scrollcache = epoch->attrc[LV_PANNING] & 0x07;
            epoch->scrollcache = 0;
        }
        if (epoch->scanline == (epoch->crtc[LC_CURSOR_ROW_START] & 31))
            epoch->cursorvisible = 1;
    }
}

static void
epoch_vram_write(uint32_t addr, uint8_t val, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    // epoch_log("epoch_vw: %x %x\n", addr, val);
    addr &= EPOCH_MASK_VRAM;
    epoch->vram[addr] = val;
    epoch->fullchange = 3;
}
static uint8_t
epoch_vram_read(uint32_t addr, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    addr &= EPOCH_MASK_VRAM;
    return epoch->vram[addr];
}

/* The adapter's RAM has no parity bits, so a write into it with parity
   updating enabled latches a parity error while the adapter's I/O is off.
   The 5535-M's 0x47 test (F8246) depends on it: it walks 0xAC000-0xFB000 and
   then requires port 0xA0 bit 0 to be set, to test the error latch and its
   clear through port 0xA2. The 3477-S runs with that I/O open, so its
   display stores must not re-latch the error after the handler
   acknowledges it. */
static void
epoch_parity_device_write(epoch_t *epoch)
{
    if (epoch->parityenabled && !epoch->crtioenabled)
        epoch->parityerror = 1;
}

/* The video RAM is only decoded for word accesses (the ROM's video code uses
   word stores), but the parity latch still reacts to byte stores: the 5535-M's
   0x47 test stores bytes across 0xAC000-0xFB000 (F8251/F8259) and then requires
   port 0xA0 bit 0 to be set so it can test the latch and its clear. The 3477-S
   is the exception: IBMBIO stores its ANK font with byte stores. */
static void
epoch_vram_writeb(uint32_t addr, uint8_t val, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;

    epoch_parity_device_write(epoch);
    if (epoch_is_3477) {
        cycles -= video_timing_get(&epoch->timing)->write_b;
        /* The IPL copies the 55 glyph blocks in order; block 54 is the
           last one, so a write into 0x1B00-0x1B7F completes the set. */
        if (((addr - 0xA0000) >= 0x1B00) && ((addr - 0xA0000) < 0x1B80))
            epoch->plane_font = 1;
        epoch_vram_write(addr - 0xA0000, val, epoch);
    }
}

static void
epoch_vram_writew(uint32_t addr, uint16_t val, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;

    epoch_parity_device_write(epoch);
    // epoch_log("%04X:%04X epoch_vww: %x, val %x DS %x SI %x ES %x DI %x %x\n", cs >> 4, cpu_state.pc, addr, val,DS,SI,ES,DI, epoch->crtc[LC_INTERLACE_AND_SKEW]);
    // epoch_log("%04X:%04X epoch_vww: %x, val %x cm %x\n", cs >> 4, cpu_state.pc, addr, val, epoch->crtmode);
    cycles -= video_timing_get(&epoch->timing)->write_w;
    addr -= 0xA0000;
    if (!(epoch->crtmode & 0x02) && !(epoch->font24)) {
        uint32_t toaddr, bitnum;

        /* rw one word with 9 bits */
        /* virtual: 20000h (0010b, 0011b) -> real: 00001h (0000b, 0001b) */
        toaddr = getaddr_9bitword(addr);
        bitnum   = toaddr & 7;
        epoch_vram_write(toaddr, val & 0xff, epoch);
        
        /* get 9th bit */
        toaddr >>= 3;
        toaddr += 0x20000; /* real: C0000h */
        val >>= 15;
        val <<= bitnum;

        /* mask to update one bit */
        val |= (epoch_vram_read(toaddr, epoch) & (~(1 << bitnum)));
        epoch_vram_write(toaddr, val, epoch);
        // epoch_log("%x %x\n", toaddr, val);
        // epoch_log("%x %x\n", addr, val);
    } else {/* is graphic mode */
        if (epoch_is_3477 && (addr >= 0x1B00) && (addr < 0x1B80))
            epoch->plane_font = 1;
        epoch_vram_write(addr, val & 0xff, epoch);
        epoch_vram_write(addr + 1, val >> 8, epoch);
    }
    // epoch_log("%x %x\n", addr, val);
}

static uint16_t
epoch_vram_readw(uint32_t addr, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    cycles -= video_timing_get(&epoch->timing)->read_w;
    addr -= 0xA0000;
    // epoch_log("%04X:%04X epoch_vrw: %x cm %x\n", cs >> 4, cpu_state.pc, addr, epoch->crtmode);
    if (!(epoch->crtmode & 0x02) && !(epoch->font24)) {
        uint16_t ret;
        uint32_t bitnum;
        uint32_t toaddr;
        /* rw one word with 9 bits */
        /* virtual: 20000h (0010b, 0011b) -> real: 00001h (0000b, 0001b) */
        toaddr = getaddr_9bitword(addr);
        bitnum   = toaddr & 7;
        ret = epoch_vram_read(toaddr, epoch);
        /* get 9th bit */
        toaddr >>= 3;
        toaddr += 0x20000; /* real: C0000h */
        ret |= (epoch_vram_read(toaddr, epoch) << (8 + 7 - bitnum)) & 0x8000;
        return ret;
        // return epoch_vram_read(addr, epoch) | (epoch_vram_read(addr + 1, epoch) << 8);
    } else {/* is graphic mode */
        return epoch_vram_read(addr, epoch) | (epoch_vram_read(addr + 1, epoch) << 8);
    }
}


static void
epoch_cram_write(uint32_t addr, uint8_t val, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    addr &= EPOCH_MASK_CRAM;
    epoch->cram[addr] = val;
    epoch->fullchange = 3;
    // epoch_log("cw %04X:%04X %04X %02X\n", cs >> 4, cpu_state.pc, addr, val);
}
static void
epoch_cram_writeb(uint32_t addr, uint8_t val, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    // epoch_log("epoch_cram_writeb: Write to %x, val %x\n", addr, val);
    cycles -= video_timing_get(&epoch->timing)->write_b;
    epoch_cram_write(addr, val, epoch);
}
static void
epoch_cram_writew(uint32_t addr, uint16_t val, void *priv)
{
    // epoch_log("epoch_cram_writ   ew: Write to %x, val %x\n", addr, val);
    epoch_t *epoch = (epoch_t *) priv;
    cycles -= video_timing_get(&epoch->timing)->write_w;
    epoch_cram_write(addr, val & 0xff, epoch);
    epoch_cram_write(addr + 1, val >> 8, epoch);
}

static uint8_t
epoch_hiram_readb(uint32_t addr, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;

    if (epoch_is_3477 && (addr >= EPOCH_GEN_BASE))
        return epoch->gen[((uint32_t) epoch->genbank * EPOCH_GEN_SIZE) +
                          (addr - EPOCH_GEN_BASE)];

    return epoch->hiram[(addr - EPOCH_HIRAM_BASE) % EPOCH_HIRAM_SIZE];
}

static uint16_t
epoch_hiram_readw(uint32_t addr, void *priv)
{
    return epoch_hiram_readb(addr, priv) | (epoch_hiram_readb(addr + 1, priv) << 8);
}

static void
epoch_hiram_writeb(uint32_t addr, uint8_t val, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;

    if (epoch_is_3477 && (addr >= EPOCH_GEN_BASE)) {
        /* The generator banks stay as the IPL left them: IBMBIO's clear pass
           would otherwise wipe the only font on this panel. */
        return;
    }

    epoch->hiram[(addr - EPOCH_HIRAM_BASE) % EPOCH_HIRAM_SIZE] = val;
}

static void
epoch_hiram_writew(uint32_t addr, uint16_t val, void *priv)
{
    epoch_hiram_writeb(addr, val & 0xff, priv);
    epoch_hiram_writeb(addr + 1, val >> 8, priv);
}

static uint8_t
epoch_cram_read(uint32_t addr, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    addr &= EPOCH_MASK_CRAM;
    return epoch->cram[addr];
}
static uint8_t
epoch_cram_readb(uint32_t addr, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    cycles -= video_timing_get(&epoch->timing)->read_b;
    return epoch_cram_read(addr, epoch);
}

static uint16_t
epoch_cram_readw(uint32_t addr, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    cycles -= video_timing_get(&epoch->timing)->read_w;
    return epoch_cram_read(addr, epoch) | (epoch_cram_read(addr + 1, epoch) << 8);
}

/* The board decodes 640 KB, but only the installed RAM is backed by the
   memory buffer: a larger address is open bus, so it must neither reach
   mem_read_ram()/mem_write_ram() nor be given a parity bit. */
static int
epoch_ram_present(uint32_t addr)
{
    return addr < (mem_size << 10);
}

/* Parity state of one byte; addresses outside RAM are not tracked. */
static void
epoch_parity_mark(epoch_t *epoch, uint32_t addr, int stale)
{
    if (epoch_ram_present(addr) && (addr < 0xA0000)) {
        const uint8_t mask = (uint8_t) (1 << (addr & 7));
        if (stale)
            epoch->paritybad[addr >> 3] |= mask;
        else
            epoch->paritybad[addr >> 3] &= (uint8_t) ~mask;
    }
}

static int
epoch_parity_check(epoch_t *epoch, uint32_t addr)
{
    if (epoch_ram_present(addr) && (addr < 0xA0000))
        return (epoch->paritybad[addr >> 3] >> (addr & 7)) & 1;
    return 0;
}

static uint8_t
epoch_parity_readb(uint32_t addr, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    int      newerr = 0;

    if (epoch->parityenabled != 0) {
        if (epoch_parity_check(epoch, addr) || epoch->parityforce || epoch->parityarm) {
            newerr = (epoch->parityerror == 0);
            epoch->parityerror = 1;
            /* The 3477-S's test arm is consumed by the very next read. */
            if (epoch_is_3477) {
                epoch->parityforce = 0;
                epoch->parityarm   = 0;
            }
        }
        if ((epoch->parityerror != 0) && (epoch->parityenabled != 0)) {
            epoch->parityerroraddr = (addr >> 16) & 0xFF; /* X000:0 */
            epoch_log("%04X:%04X perror at %0X\n", cs >> 4, cpu_state.pc, addr);
            if (nmi_mask && (!epoch_is_3477 || newerr))
                nmi_raise();
        }
    }
    if (epoch->lowmemorydisabled) {
        if ((addr >= 0x40000) && (addr < 0xA0000)) {
            epoch_log("%04X:%04X mrerror at %0X\n", cs >> 4, cpu_state.pc, addr);
            return EPOCH_INVALIDACCESS8;
        }
    }
    if (!epoch_ram_present(addr))
        return 0xff;
    return mem_read_ram(addr, priv);
}

static uint16_t
epoch_parity_readw(uint32_t addr, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    int      newerr = 0;

    if (epoch->parityenabled != 0) {
        if (epoch_parity_check(epoch, addr) || epoch_parity_check(epoch, addr + 1) || epoch->parityforce || epoch->parityarm) {
            newerr = (epoch->parityerror == 0);
            epoch->parityerror = 1;
            if (epoch_is_3477) {
                epoch->parityforce = 0;
                epoch->parityarm   = 0;
            }
        }
        if ((epoch->parityerror != 0) && (epoch->parityenabled != 0)) {
            epoch->parityerroraddr = (addr >> 16) & 0xFF;
            epoch_log("%04X:%04X perror at %X\n", cs >> 4, cpu_state.pc, addr);
            if (nmi_mask && (!epoch_is_3477 || newerr))
                nmi_raise();
        }
    }
    if (epoch->lowmemorydisabled) {
        if ((addr >= 0x40000) && (addr < 0xA0000)) {
            epoch_log("%04X:%04X mrerror at %X\n", cs >> 4, cpu_state.pc, addr);
            return EPOCH_INVALIDACCESS16;
        }
    }
    if (!epoch_ram_present(addr) || !epoch_ram_present(addr + 1))
        return 0xffff;
    return mem_read_ramw(addr, priv);
}

/* A write stores a fresh parity bit unless parity updating is off or the
   error test mode is set, in which case the byte keeps a stale one. The
   3477-S's ROS tests exactly that at F8779: it writes with bit 3 of A0h
   clear, sets it, and requires the read-back to report an error. */
static int
epoch_parity_stale(epoch_t *epoch)
{
    return (epoch->parityenabled == 0) || epoch->parityforce;
}

static void
epoch_parity_writeb(uint32_t addr, uint8_t val, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    // epoch_log("%04X:%04X mw %0X\n", cs >> 4, cpu_state.pc, addr);
    epoch_parity_mark(epoch, addr, epoch_parity_stale(epoch));
    if (epoch->lowmemorydisabled) {
        if ((addr >= 0x40000) && (addr < 0xA0000)) {
            epoch_log("%04X:%04X mwerror at %X\n", cs >> 4, cpu_state.pc, addr);
            return;
        }
    }
    if (!epoch_ram_present(addr))
        return;
    mem_write_ram(addr, val, priv);
}
static void
epoch_parity_writew(uint32_t addr, uint16_t val, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    epoch_parity_mark(epoch, addr, epoch_parity_stale(epoch));
    epoch_parity_mark(epoch, addr + 1, epoch_parity_stale(epoch));
    if (epoch->lowmemorydisabled) {
        if ((addr >= 0x40000) && (addr < 0xA0000)) {
            epoch_log("%04X:%04X mwerror at %X\n", cs >> 4, cpu_state.pc, addr);
            return;
        }
    }
    if (!epoch_ram_present(addr) || !epoch_ram_present(addr + 1))
        return;
    mem_write_ramw(addr, val, priv);
}

/* Software timer (IRQ7): a free-running timer controlled via port 0xA6.
   Writing 1 arms it (first fire after EPOCH_SWTIMER_FIRST), writing 0 from
   IRQ handler acknowledges. This callback raises IRQ7 and re-arms itself. */
static void
epoch_swtimer_callback(void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;

    picint(EPOCH_IRQ7_BIT);
    timer_advance_u64(&epoch->swtimer_timer,
                      ((epoch_is_5535 || epoch_is_5550m || cpu_legacy_808x) ? EPOCH_SWTIMER_PERIOD : EPOCH_SWTIMER_PERIOD_5550) * TIMER_USEC);
}

/* POST stage restart: a soft reset, so RAM (and the stage register the IPL
   left behind) survives while the processor comes out of protected mode. */
static void
epoch_pulse_timer(UNUSED(void *priv))
{
    softresetx86();
}

/* True while the CPU is inside the IRQ7 (software timer) handler, whose
   acknowledge must not disarm the free-running timer; only a write that
   clears the arm bit from normal code (e.g. the FE67:0191 DMA-test cleanup)
   stops it. The 5550 acknowledges at FC00:0619; the 5535-M's handler counts
   the interrupts at F800:0EDC and acknowledges at F800:0EF5. */
static int
epoch_in_swtimer_isr(void)
{
    if (epoch_is_5535)
        return ((cs >> 4) == 0xf800) && (cpu_state.pc >= 0x0edc) && (cpu_state.pc <= 0x0efb);
    else if (epoch_is_5550m)
        return ((cs >> 4) == 0xf800) && (cpu_state.pc >= 0x0e55) && (cpu_state.pc <= 0x0e74);

    return ((cs >> 4) == 0xfc00) && (cpu_state.pc >= 0x600) && (cpu_state.pc <= 0x61f);
}

/* val bit 0 set = arm, clear = acknowledge (from the IRQ7 handler) or disarm. */
static void
epoch_swtimer_write(epoch_t *epoch, uint8_t val)
{
    if (val & 1) {
        epoch->swtimer = 1;
        /* Armed: start the free-running timer with a short first delay. */
        timer_set_delay_u64(&epoch->swtimer_timer, EPOCH_SWTIMER_FIRST * TIMER_USEC);
    } else if (!epoch_in_swtimer_isr()) {
        epoch->swtimer = 0;
        timer_disable(&epoch->swtimer_timer);
    }
}

static uint8_t
epoch_misc_in(uint16_t port, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    uint8_t           ret = 0xff;

    switch (port) {
        /* Character generator bank select (bits 7-5) plus the display-plane
           control the ROS keeps in the low bits. */
        case 0x400:
            if (epoch_is_3477)
                ret = (uint8_t) ((epoch->genbank << 5) | epoch->dispctrl);
            break;
/*
I/O A0h R:
xxxx xxx1: Memory or parity error?
xxxx xx1x: Test switch (physical switch on the rear panel)
x1xx xxxx: Sense DREQ? (only used in diag test)
0xxx xxxx: Coprocessor installed?
*/
        case 0xA0:
            ret = 0;
            if (epoch->parityenabled)
                ret |= epoch->parityerror & 1;
            /* Bit 3: the IPL asked for a restart at a POST stage, so this
               reset came from its own HLT (F812D tests it to reach the stage
               dispatcher at F8003 instead of the power-on path). */
            if ((epoch_is_5535 || epoch_is_5550m) && epoch->warmstart)
                ret |= 0x08;
            if (fpu_type == FPU_NONE)
                ret |= 0x80;
            for (int i = 0; i < 2; i++)
                if (dma_get_drq(i))
                    ret |= 0x40;
            if (epoch->testmode)
                ret |= 0x02;
            /* Bit 5 is an undocumented status that reads set. The 5535-M's
               IPL requires it after the timer-2 test and retries that test
               while it is set, so a clear bit turns the test into a hard
               failure. */
            if (epoch_is_5535 || epoch_is_5550m)
                ret |= 0x20;
            /* The 3477-S's IPL walks memory and polls this bit; while it is
               clear, the walk restarts the ROS through FFF3:000C every pass. */
            if (epoch_is_3477)
                ret |= 0x10;
            /* 5550-M unknown timer used in the IPL.
               Here this simply counts the I/O access, and set the flag. */
            if (epoch_is_5550m) {
                if (epoch->bat_count > 0)
                    epoch->bat_count--;
                else if (epoch->bat_count == 0)
                    ret |= 0x10;
            }
            break;
        case 0xA1: /* High address where memory error occured */
            ret = epoch->parityerroraddr;
            break;
/*
I/O A2h R: 
xxxx 0x0x: Color 16 CRT
xxxx 1x0x: Mono 24 CRT ?
xxxx xx1x: Mono 16 CRT
xx1x xxxx: No hard drive
x1xx xxxx: No floppy drive
1xxx xxxx: No (bootable?) hard drive
*/
        case 0xA2:
            if (epoch_is_3477) {
                /* (0xA2 & 0xA0) == 0x80 names the 24-dot panel, and IBMBIO picks
                   the 3472/3477 banner with `test al,0x80`, so bit 7 stays set. */
                ret = epoch->font24 ? 0x88 : 0x22;
            } else if (epoch->font24)
                ret = 0xA8; /* Mono 24 */
            else
                ret = 0xA2; /* Mono 16 */
            break;
/*
I/O A3h R: 
xxxx x111: Main RAM 256 KB
xxxx x110: Main RAM 384 KB
xxxx x100: Main RAM 512 KB
xxxx x000: Main RAM 640 KB
xxxx 0xxx: Serial port COM1 3f8h (built in 5535, 5551-M1x; option for others)
xxx0 xxxx: Serial port COM2 2f8h (no option for 5535; option for others)
xx0x xxxx: Printer port?
*/
        case 0xA3:
            ret = 0xC0;
            if (epoch->uart[0] == NULL)
                ret |= 0x08;
            if (epoch->uart[1] == NULL)
                ret |= 0x10;
            if (mem_size < 384)
                ret |= 0x07;
            else if (mem_size < 512)
                ret |= 0x06;
            else if (mem_size < 640)
                ret |= 0x04;
            break;
        case 0xA4:
            ret = 0;
            break;
        case 0xA5:
            ret = 0x08; /* Bit 3: Keyboard connected? */
            break;
        case 0xA6: /* Software timer status (bit 0 = armed) */
            ret = epoch->swtimer;
            break;
        case 0xA7:
            ret = 0;
            break;
        /* 5550-M, 5535-M memory configuration block. */
        case 0x284: /* block-present bitmap, low half */
        case 0x285: /* block-present bitmap, high half */
            ret = (port & 1) ? (epoch->mem_present >> 8) : (epoch->mem_present & 0xff);
            break;
        case 0x286: /* status low: the two control bits mirrored into the nibble */
            ret = (epoch->mem_ctrl & 0x80 ? 0x0a : 0x00) |
                  (epoch->mem_ctrl & 0x40 ? 0x05 : 0x00);
            break;
        case 0x287: /* status high: the last 0x288 value's high half */
            ret = (epoch->mem_cfg >> 8) & 0xff;
            break;
        /* 5550-M available banked-memory page */
        case 0x394:
            if (epoch_is_5550m)
                ret = 0xfd | (epoch->bank_select & 0x02); /* Only bank 1 is available */
            break;
        case 0x395:
            if (epoch_is_5550m)
                ret = 0xfe;
            break;
        default:
            break;
    }
    epoch_log("%04X:%04X I/O In %02X: %02X\n", cs >> 4, cpu_state.pc, port, ret);
    return ret;
}

static void
epoch_misc_out(uint16_t port, uint8_t val, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    pit_intf_t *pit_intf = &pit_devs[0];

    // dev->regs[port & 0x0007] = val;
    // epoch_log("%04X:%04X I/O Out %02X: %02X\n  AX=%04X BX=%04X CX=%04X DX=%04X ES=%04X DI=%04X DS=%04X SI=%04X\n",
    //      cs >> 4, cpu_state.pc, port, val, AX, BX, CX, DX, ES, DI, DS, SI);
    if (port != 0x44)
        epoch_log("%04X:%04X I/O Out %02X: %02X\n", cs >> 4, cpu_state.pc, port, val);

    switch (port) {
        case 0x44:
            for (uint8_t i = 0; i < 3; i++) {
                pit_intf->set_gate(pit_intf->data, i, val & 1);
            }
            break;
/*
I/O A0h W:
x1xx xxxx: Enable parity update (Disable this -> Write data -> Enable this -> Read data, causes NMI)
1xxx xxxx: Enable NMI check
*/
        case 0xA0:
            if (epoch_is_3477) {
                /* On this machine bit 3 is the parity enable: its tests store a
                   byte with it clear (0x20) and read it back with it set
                   (0x28), which is the write-off/read-on check.  Bit 7 arms one
                   forced error on its 0->1 edge for the NMI test loop, while
                   bit 0 in the hand-off value (0xA9) cancels that arm: those
                   writes must not inject an error into the terminal UI. */
                if (val & 0x01)
                    epoch->parityarm = 0;
                else if ((val & 0x80) && !nmi_mask)
                    epoch->parityarm = 1;
                epoch->parityenabled = val & 0x08;
                epoch->parityforce   = 0;
            } else {
                epoch->parityenabled = val & 0x40; /* 1 = Enable read/write with parity */
                /* Bit 3: parity error test mode (see epoch_t). */
                epoch->parityforce = (val & 0x08) != 0;
            }
            /* A latched parity error that predates the NMI enable must reach
               the handler once the ROS opens bit 7, or the error stays set
               with nobody left to acknowledge it. */
            if (epoch_is_3477 && !nmi_mask && (val & 0x80) && epoch->parityerror)
                nmi_raise();
            nmi_mask = val & 0x80;
            /* The 5535-M arms and acknowledges the software timer here
               (out A0h, 41h / 40h) instead of on port 0xA6. */
            if (epoch_is_5535 || epoch_is_5550m)
                epoch_swtimer_write(epoch, val);
            break;
        case 0xA1:
            /* Diagnostics LED / POST checkpoint (used by debug card module).
               Value 0x4F is also the POST restart command: it resets the
               processor, but only after the IPL has named the stage it wants
               to resume at (F9128/other checkpoints write other values). 
               xxx0 xxxx: Testmode LED On (5551-M) */
            if ((epoch_is_5535 || epoch_is_5550m) && epoch->resetarmed && (val == 0x4f)) {
                epoch->resetarmed = 0;
                epoch->warmstart  = 1;
                timer_set_delay_u64(&epoch->pulse_timer, EPOCH_RESET_PULSE * TIMER_USEC);
            }
            break;
        case 0xA2:
            /* Reset memory error bit. Only the reported error is cleared, not
               the test mode, so an IPL can acknowledge and re-check. */
            epoch->parityerror = 0;
            break;
        case 0xA4:
            if (epoch_is_5550m)
                epoch->bat_count = 80 * (val & 0x0F);
            break;
        case 0xA6:
            /* Software timer (IRQ7) arm/ack. Bit 0 set arms it; a write
               with bit 0 clear and no other bit is either the IRQ handler's
               acknowledge (which must keep the timer running so the ROM BAT
               can count five IRQ7s) or a disarm from normal code. Only the
               latter stops it. */
            if (val & 1)
                epoch_swtimer_write(epoch, 1);
            else if ((val & 0xfe) == 0)
                epoch_swtimer_write(epoch, 0);
            break;
        /* 5535-M memory configuration block. The IPL writes 0x288 with a word,
           and 0x280/0x286 are write-only there. */
        case 0x280:
            /* Clearing the block back to its power-on state: the IPL writes
               zero here before checking that 0x286 reads the default, so
               the control bits a previous POST left in 0x282/0x28A must
               not survive this write - the check halts the machine on a
               warm start otherwise. */
            epoch->mem_ctrl = 0xc0;
            epoch->mem_cfg  = 0;
            break;
        case 0x282:
        case 0x28A:
            epoch->mem_ctrl = val;
            break;
        case 0x288:
            epoch->mem_cfg = (epoch->mem_cfg & 0xff00) | val;
            break;
        case 0x289:
            epoch->mem_cfg = (epoch->mem_cfg & 0x00ff) | (val << 8);
            break;
        case 0x2FF:
            if (epoch->uart[1] != NULL) {
                if (val & 0x80)
                    serial_setup(epoch->uart[1], 0x2f8, 1);
                else
                    serial_remove(epoch->uart[1]);
            }
            break;
        /* Only the 5550's IPL drives this window; the 5535-M always has
           0x40000-0x9FFFF and its memory-size walk requires that. */
        case 0x310 ... 0x312:
            if (!epoch_is_5535) {
                epoch->lowmemorydisabled = 0;
                mem_mapping_set_addr(&ram_low_mapping, 0x00000, 0xA0000);
                epoch_log("Low memory enabled\n");
            }
            break;
        case 0x314 ... 0x316:
            if (!epoch_is_5535) {
                epoch->lowmemorydisabled = 1;
                mem_mapping_set_addr(&ram_low_mapping, 0x00000, 0x40000);
                epoch_log("Low memory disabled\n");
            }
            break;
        /* 3477-S system ROS page select (write-only). 
           5550-M/P internal 384 kB bank-switched memory (remap 0xA0000-FFFFF to 0x40000-9FFFF) */
        case 0x390:
            if (epoch_is_3477)
                epoch_rom_select(val);
            /* 1111 aaab (aaa: page, b: card enabled(?), both are inversed) 
               Only one bank (384 kB) is available for 5550-M/P. */
            if (epoch_is_5550m) {
                epoch->bank_select = val;
                val = ~val;
                epoch->lowmemorydisabled = 1;
                mem_mapping_disable(&ram_low_mapping);
                mem_mapping_disable(&ram_mid_mapping);
                if (val & 1) {
                    epoch->lowmemorydisabled = 0;
                    mem_mapping_enable(&ram_low_mapping);
                } else if (val & 2) {
                    epoch->lowmemorydisabled = 0;
                    mem_mapping_enable(&ram_mid_mapping);
                }
            }
            break;
        /* 3477-S font card page latch (6 bits = 32 x 32 KB pages). */
        case 0x3E3:
            if (epoch_is_3477) {
                /* The guest selecting a card page means the card is the font
                   source again (IBMBIO's glyph fetch does exactly this). */
                epoch->plane_font = 0;
                epoch_fontcard_set_page(epoch, val & 0x3f);
            }
            break;
        case 0x3FF:
            if (epoch->uart[0] != NULL) {
                if (val & 0x80)
                    serial_setup(epoch->uart[0], 0x3f8, 1);
                else
                    serial_remove(epoch->uart[0]);
            }
            break;
        case 0x400:
            if (epoch_is_3477) {
                epoch->dispctrl = val & 0x1f;
                epoch->genbank  = (val >> 5) & (EPOCH_GEN_BANKS - 1);
            }
            break;
        default:
            break;
    }
}
typedef struct epochkbd_t {
    int want_irq;
    int blocked;
    uint8_t irq_state;

    uint8_t pa;
    uint8_t pb;
    uint8_t clk_hold;
    uint8_t key_waiting;
    int8_t kbd_readdata_step;
    int mouse_enabled;
    int mouse_queue_num;
    int kbc_resetstep;
    uint8_t mouse_queue[4];

    pc_timer_t send_delay_timer;
} epochkbd_t;

static uint8_t key_queue[16]; /* buffer in the keyboard */
static int     key_queue_start = 0;
static int     key_queue_end   = 0;

static void
kbd_epoch_poll(void *priv)
{
    epochkbd_t *kbd = (epochkbd_t *) priv;

    timer_advance_u64(&kbd->send_delay_timer, 250 * TIMER_USEC);

    if (kbd->pb & 0x04) /* controller is sending something to keyboard */
        return;

    if (kbd->kbd_readdata_step < 16)
        kbd->kbd_readdata_step++;
    
    if (!(kbd->pb & 0x08)) /* keyboard interrupt is disabled */
        return;

    if (kbd->want_irq && kbd->kbd_readdata_step >= 16) {
        if (kbd->blocked) {
            kbd->want_irq  = 0;
            kbd->irq_state = 1;
            picint(EPOCH_IRQ3_BIT);
            epoch_kbdlog("epochkbd: kbd_poll(): keyboard_xt : take IRQ\n");
        } else {
            kbd->pa                = kbd->key_waiting;
            kbd->kbd_readdata_step = -4;
            kbd->blocked           = 1;
        }
    }

    if (!kbd->blocked) {
        if (kbd->mouse_queue_num > 0) {
            kbd->mouse_queue_num--;
            kbd->key_waiting = kbd->mouse_queue[kbd->mouse_queue_num];
            epoch_kbdlog("epochkbd: reading %02X from the mouse queue at %i\n", kbd->key_waiting, kbd->mouse_queue_num);
            kbd->want_irq = 1;
        } else if (key_queue_start != key_queue_end) {
            kbd->key_waiting = key_queue[key_queue_start];
            epoch_kbdlog("epochkbd: reading %02X from the key queue at %i\n",
                         kbd->key_waiting, key_queue_start);
            key_queue_start = (key_queue_start + 1) & 0x0f;
            kbd->want_irq   = 1;
        }
    }
}

static void
kbd_epoch_adddata_process(uint16_t val, void (*adddata)(uint16_t val))
{
    // uint8_t num_lock = 0;
    // uint8_t shift_states = 0;

    if (!adddata)
        return;

    // keyboard_get_states(NULL, &num_lock, NULL, NULL);
    // shift_states = keyboard_get_shift() & STATE_LSHIFT;

    // /* If NumLock is on, invert the left shift state so we can always check for
    //    the the same way flag being set (and with NumLock on that then means it
    //    is actually *NOT* set). */
    // if (num_lock)
    //     shift_states ^= STATE_LSHIFT;

    adddata(val);
}

static void
kbd_epoch_adddata(uint16_t val)
{
    key_queue[key_queue_end] = val;
    epoch_log("epochkbd: %02X added to key queue at %i\n",
            val, key_queue_end);
    key_queue_end = (key_queue_end + 1) & 0x0f;
}

static void
kbd_adddata_ex(uint16_t val)
{
    if (val < 0x100)
        kbd_epoch_adddata_process(val, kbd_epoch_adddata);
}

static void
kbd_epoch_softreset(void *priv)
{
    epochkbd_t *kbd = (epochkbd_t *) priv;
    key_queue_start = key_queue_end = 0;
    kbd->kbd_readdata_step          = 16;
    kbd->want_irq                   = 0;
    kbd->blocked                    = 0;
    kbd->clk_hold                   = 0;
    kbd->mouse_queue_num            = 0;
    kbd->blocked                    = 0;
    kbd->irq_state                  = 0;
    kbd->pa                         = 0;
    picintc(EPOCH_IRQ3_BIT);
}
/*
I/O 61h W:
xxxx xxx1: Generate one-shot 580 us negative pulse to make a click sound
xxxx xx1x: Beep
xxxx x1xx: Hold clock line low (used to reset kbd)
xxxx 1xxx: Enable kbd?
xxx1 xxxx: Send data from system to kbd
1xxx xxxx: Clear buffer?
*/
static void
kbd_write(uint16_t port, uint8_t val, void *priv)
{
    epochkbd_t *kbd = (epochkbd_t *) priv;
    uint8_t     new_clock;
    epoch_kbdlog("%04X:%04X epochkbd: Port %02X out: %02X BX: %04x", cs >> 4, cpu_state.pc, port, val, BX);
    epoch_kbdlog(" Clk: %x %x\n", kbd->blocked, kbd->clk_hold);

    switch (port) {
        case 0x60: /* Diagnostic Output */
            if ((kbd->pb & 0x10) && ((val & 0xf0) == 0xd0)) {
                kbd->mouse_enabled = 1;
                epoch_kbdlog("epochkbd: Mouse is enabled.\n");
            }
            break;
        case 0x61: /* Keyboard Control Register (aka Port B) */
            kbd->pb = val;

            if (val == 0x00) {
                /* The IPL writes 0x00 to port B at the start of the keyboard
                   test to disable the keyboard. Discard any leftover keydata
                   (e.g. the tail of a Ctrl+Alt+Del scancode that the ROM did 
                   not consume before reset) so the clock-poll that follows 
                   sees an idle line. */
                key_queue_start        = key_queue_end = 0;
                kbd->kbd_readdata_step = 16;
                kbd->want_irq          = 0;
            }

            if ((val & 0x18) == 0x08) {
                new_clock = !(val & 0x04);
                /* Trigger kbd reset after the clk line is reset to a high level */
                if (kbd->clk_hold && new_clock) {
                    kbd->mouse_enabled = 0;
                    kbd_epoch_softreset(kbd);
                    epoch_kbdlog("epochkbd: Starting keyboard reset sequence.\n");
                    /* IBM 5556 keyboards send three bytes of identification code in the reset sequence.
                       DOS K3.44 supports following IDs: 
                        A5xx1x: ? (standard layout)
                        A6xx1x: AIUEO RPQ Keyboard
                        B1xx1x, B2xx1x: Type 3, 4 Keyboard (1972 JIS layout)
                        B5xx1x: ? (standard layout)
                        AA----: XT keyboard? (The IPL supports it, but the Japanese DOS doesn't) 
                    */
                    kbd_epoch_adddata(0xA5); /* A5xx1x: 5556-001, 002 (standard layout) */
                    kbd_epoch_adddata(0x00);
                    kbd_epoch_adddata(0x10);
                    keyboard_set_in_reset(1);
                }
            } else if ((val & 0x18) == 0x18) {
                new_clock = !(val & 0x04);
                if (kbd->clk_hold && new_clock) {
                    kbd_epoch_softreset(kbd);
                    epoch_kbdlog("epochkbd: Starting mouse reset sequence.\n");
                    kbd_epoch_adddata(0x00);
                }
            }

            if (kbd->pb & 0x08)
                kbd->clk_hold = !!(kbd->pb & 0x04);

            timer_process();
            // if(!speaker_enable && (val & 2)) epoch_log("Buz!\n");
            speaker_set_input(val & 2, val & 2);
            pit_devs[0].set_gate(pit_devs[0].data, TIMER_CTR_2, val & 2);

            if (val & 0x80) {
                /* clear buffer */
                kbd->pa      = 0;
                kbd->blocked = 0;
                kbd->irq_state = 0;
                picintc(EPOCH_IRQ3_BIT);
            }

            break;
        default:
            break;
    }
}

/*
I/O 60h R Data    (Mirror: 64h, also 60-67h mirrored in 68-6Fh, 70-77h, 78-7Fh)
I/O 61h R Control (Mirror: 65h)
xxxx xx1x: Beep input
xxxx x1xx: KB -CLK
xxxx 1xxx: KB -DATA
I/O 66h R Key Lock
*/
static uint8_t
kbd_read(uint16_t port, void *priv)
{
    epochkbd_t *kbd = (epochkbd_t *) priv;
    uint8_t     ret = 0;

    switch (port) {
        case 0x60: /* Keyboard Data Register  (aka Port A) */
            ret = kbd->pa;
            if (keyboard_get_in_reset() && (ret == 0x10))
                keyboard_set_in_reset(0);
            break;

        case 0x61: /* Keyboard Control Register (aka Port B) */
            ret = kbd->pb & 0xf0; /* reset sense bit */
            ret |= 0x0c;          /* reset sense bit */
            if (kbd->kbd_readdata_step < 16) {
                ret &= 0xf3;
                switch (kbd->kbd_readdata_step) {
                    case -4:
                        ret |= 0x0c; /* start bit */
                        break;
                    case -3:
                        ret |= 0x0c; /* start bit */
                        break;
                    case -2:
                        ret |= 0x08; /* start bit */
                        break;
                    case -1:
                        ret |= 0x0c; /* start bit */
                        break;
                    default:
                        if (!!(kbd->kbd_readdata_step & 1))
                            ret |= 0x04;
                        if ((kbd->key_waiting >> (kbd->kbd_readdata_step >> 1)) & 1)
                            ret |= 0x08;
                        break;
                }
                epoch_kbdlog("  rdata step: %d %x %x\n", kbd->kbd_readdata_step, ret & 0x08, ret & 0x04);
            }

            /* Bit 1: Timer 2 (Speaker) out state */
            if (pit_devs[0].get_outlevel(pit_devs[0].data, TIMER_CTR_2) && speaker_enable)
                ret &= 0xfd; /* 1111 1101 */
            else
                ret |= 0x02;

            break;
        case 0x62 ... 0x67: /* 0x66 bit 0: -Key Lock on the front panel */
            ret = 0xff;
            break;
        default:
            break;
    }
    // if (port != 0x61)
        epoch_kbdlog("%04X:%04X epochkbd: Port %02X in : %02X pb: %02x CX: %04x\n", cs >> 4, cpu_state.pc, port, ret, kbd->pb, CX);
    return ret;
}

static void
kbd_reset(void *priv)
{
    epochkbd_t *kbd = (epochkbd_t *) priv;

    kbd_epoch_softreset(kbd);
    kbd->pb = 0x00;

    keyboard_scan      = 1;
    kbd->mouse_enabled = 0;
}

static void *
kbd_init(const device_t *info)
{
    epochkbd_t *kbd;

    kbd = (epochkbd_t *) calloc(1, sizeof(epochkbd_t));

    io_sethandler(0x0060, 8,
                  kbd_read, NULL, NULL, kbd_write, NULL, NULL, kbd);
    keyboard_send = kbd_adddata_ex;
    kbd_reset(kbd);

    timer_add(&kbd->send_delay_timer, kbd_epoch_poll, kbd, 1);

    keyboard_set_table(scancode_set8a);
    keyboard_set_soft_layout(KBD_SOFT_PS55);
    keyboard_mode = 0x8a;

    return kbd;
}

static void
kbd_close(void *priv)
{
    epochkbd_t *kbd = (epochkbd_t *) priv;

    /* Stop the timer. */
    timer_disable(&kbd->send_delay_timer);
    mouse_close();

    /* Disable scanning. */
    keyboard_scan = 0;
    keyboard_send = NULL;

    io_removehandler(0x0060, 2,
                     kbd_read, NULL, NULL, kbd_write, NULL, NULL, kbd);

    free(kbd);
}

static const device_t kbc_epoch_device = {
    .name          = "IBM 5556 Keyboard and Mouse",
    .internal_name = "kbc_epoch",
    .flags         = 0,
    .local         = 0,
    .init          = kbd_init,
    .close         = kbd_close,
    .reset         = kbd_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

/*
IBM 5550 DOS K3.4 Mouse Driver (Int 0Bh and 33h)
61h <- 1st kbd indata
[si+4Ch] status <- 2nd kbd indata
1xxx xxxx negative dX
x1xx xxxx bit 9 of dX
xx1x xxxx negative dY
xxx1 xxxx bit 9 of dY
xxxx x1xx cursor moved
xxxx xx1x right button
xxxx xxx1 left button
[si+4Dh] previous button status <- [si+4Ch]
[si+4Eh] dX <- 3rd kbd indata
[si+50h] dY <- 4th kbd indata
*/
static int
epoch_mouse_poll(void *priv)
{
    epochkbd_t *kbd = (epochkbd_t *) priv;
    int         dat = mouse_get_buttons_ex();
    int         dx, dy;

    if (!kbd->mouse_enabled)
        return 0;
    
    if (kbd->mouse_queue_num > 0)
        return 0;

    if (kbd->pb & 0x10)
        return 0;

    dat &= 0x03;
    if (!mouse_moved()) {
        kbd->mouse_queue[1] = 0x61;
        kbd->mouse_queue[0] = dat;
        kbd->mouse_queue_num = 2;
    } else {
        dat |= 0x04;
        mouse_subtract_x(&dx, NULL, -512, 511, 0);
        mouse_clear_x();
        if (dx < 0)
            dat |= 0x20;
        if (dx & 0x100)
            dat |= 0x10;
        mouse_subtract_y(&dy, NULL, -512, 511, 0, 0);
        mouse_clear_y();
        if (dy < 0)
            dat |= 0x80;
        if (dy & 0x100)
            dat |= 0x40;
        epoch_log("Mouse moved %x %x %x\n", dat, dx, dy);
        kbd->mouse_queue[3] = 0x61;
        kbd->mouse_queue[2] = dat;
        kbd->mouse_queue[1] = dx & 0xff;
        kbd->mouse_queue[0] = dy & 0xff;
        kbd->mouse_queue_num = 4;
    }
    return 0;
}

static void
epoch_mouse_init(epochkbd_t *kbc)
{
    /* Tell mouse driver about our internal mouse. */
    mouse_reset();
    mouse_set_buttons(2);
    mouse_set_sample_rate(30.0);
    mouse_set_poll(epoch_mouse_poll, kbc);
}

/* Updaste the RTC (Oki MSM5832) time data */
static void
epoch_nvr_time_set(uint8_t *regs, struct tm *tm)
{
    regs[epoch_nvr_SECOND1]  = tm->tm_sec % 10;
    regs[epoch_nvr_SECOND10] = (tm->tm_sec / 10);
    regs[epoch_nvr_MINUTE1]  = (tm->tm_min % 10);
    regs[epoch_nvr_MINUTE10] = (tm->tm_min / 10);
    regs[epoch_nvr_HOUR1]  = (tm->tm_hour % 10);
    regs[epoch_nvr_HOUR10] = (tm->tm_hour / 10) | 0x08; /* Bit 3: 24 hour */
    regs[epoch_nvr_WEEKDAY] = tm->tm_wday;
    regs[epoch_nvr_DAY1]    = (tm->tm_mday % 10);
    if ((tm->tm_year % 4 == 0) && (tm->tm_year % 100 != 0))
        regs[epoch_nvr_DAY10]   = (tm->tm_mday / 10) | 0x04; /* Bit 2: 29 days */
    else
        regs[epoch_nvr_DAY10]   = (tm->tm_mday / 10);
    regs[epoch_nvr_MONTH1]  = ((tm->tm_mon + 1) % 10);
    regs[epoch_nvr_MONTH10] = ((tm->tm_mon + 1) / 10);
    regs[epoch_nvr_YEAR1]   = (tm->tm_year % 10);
    regs[epoch_nvr_YEAR10]  = ((tm->tm_year % 100) / 10);
}

/* Get the chip time. */
#define nibbles(a) (regs[(a##1)] + 10 * regs[(a##10)])
static void
epoch_nvr_time_get(uint8_t *regs, struct tm *tm)
{
    tm->tm_sec = nibbles(epoch_nvr_SECOND);
    tm->tm_min = nibbles(epoch_nvr_MINUTE);
    tm->tm_hour = regs[epoch_nvr_HOUR1] + 10 * (regs[epoch_nvr_HOUR10] & 3);
    tm->tm_wday = regs[epoch_nvr_WEEKDAY];
    tm->tm_mday = regs[epoch_nvr_DAY1] + 10 * (regs[epoch_nvr_DAY10] & 3);
    tm->tm_mon  = (nibbles(epoch_nvr_MONTH) - 1);
    tm->tm_year = (nibbles(epoch_nvr_YEAR));
    if (tm->tm_year < 80)
        tm->tm_year += 100;
}

/* This is called every second through the NVR/RTC hook. */
static void
epoch_nvr_tick(nvr_t *nvr)
{
    struct tm tm;
    if (!(nvr->regs[epoch_nvr_CONTROL] & 0x40)) {
        /* Get the current time from the internal clock. */
        nvr_time_get(&tm);
        /* Update registers with current time. */
        epoch_nvr_time_set(nvr->regs, &tm);
    }
}

static void
epoch_nvr_start(nvr_t *nvr)
{
    struct tm tm;
    /* Initialize the internal and chip times. */
    if (time_sync & TIME_SYNC_ENABLED) {
        /* Use the internal clock's time. */
        if (time_keep_date) {
            /* Keep the chip's own date. */
            epoch_nvr_time_get(nvr->regs, &tm);
            nvr_time_set_date(&tm);
        }
        nvr_time_get(&tm);
        epoch_nvr_time_set(nvr->regs, &tm);
    } else {
        /* Set the internal clock from the chip time. */
        epoch_nvr_time_get(nvr->regs, &tm);
        nvr_time_set(&tm);
    }
}

/* Write to one of the chip registers. */
static void
epoch_nvr_write(uint16_t port, uint8_t val, void *priv)
{
    epoch_t *epoch      = (epoch_t *) priv;
    struct tm tm;
    if ((port != 0x360) && (port != 0x361))
        epoch_log("%04X:%04X NVR Out %02X: %02X\n", cs >> 4, cpu_state.pc, port, val);

    switch (port) {
        case 0x330 ... 0x33F: /* Write to NVRAM */
            epoch->nvr.regs[(port & 0x0f) + EPOCH_NVRAM_INDEX] = val & 0x0f;
            break;
        case 0x360:
            epoch->nvr.regs[epoch_nvr_CONTROL] = val;
            if ((val & 0x60) == 0x60) {/* Is HOLD and WRITE active?  */
                epoch->nvr.regs[val & 0xf] = epoch->nvrdata;
                /* Update internal clock */
                epoch_nvr_time_get(epoch->nvr.regs, &tm);
                nvr_time_set(&tm);
            }
            break;
        case 0x361:
            epoch->nvrdata = val & 0xf;
            break;
        case 0x368: /* Extended NVRAM: Index */
            epoch->nvrexindex = val & 0xff;
            break;
        case 0x36A: /* Extended NVRAM: Data */
            /* Register 0x10 holds the POST stage to resume at. A non-zero
               write arms the restart command (the IPL then writes 0x4F to
               0xA1); the IPL's own register-file test ends by writing
               zero here, so it leaves the command disarmed. 
               Register 0x20-3F hold memory configuration set by MSETUP in DOS K3.3-3.4. */
            if ((epoch_is_5535 || epoch_is_5550m) && (epoch->nvrexindex) == 0x10)
                epoch->resetarmed = (val & 0x0f) != 0;
            epoch->nvr.regs[epoch->nvrexindex + EPOCH_NVRAM_INDEX] = val & 0x0f;
            break;
    }
    // epoch_log("%04X:%04X I/O Out %02X: %02X\n", cs >> 4, cpu_state.pc, port, val);
}

/* Read from one of the chip registers. */
static uint8_t
epoch_nvr_read(uint16_t port, void *priv)
{
    const epoch_t *epoch = (epoch_t *) priv;
    if ((port != 0x360) && (port != 0x361))
        epoch_log("%04X:%04X NVR In %02X\n", cs >> 4, cpu_state.pc, port);
    
    switch (port) {
        case 0x330 ... 0x33F: /* Read from NVRAM index 0x00-0F */
            return epoch->nvr.regs[(port & 0x0f) + EPOCH_NVRAM_INDEX];
            break;
        case 0x361:
            if ((epoch->nvr.regs[epoch_nvr_CONTROL] & 0x50) == 0x50) /* Is HOLD and READ active? */
                return (epoch->nvr.regs[epoch->nvr.regs[epoch_nvr_CONTROL] & 0xf]);
            break;
        case 0x36A:
            return epoch->nvr.regs[epoch->nvrexindex + EPOCH_NVRAM_INDEX];
            break;
    }
    return EPOCH_INVALIDACCESS8;
}

/* Reset the RTC registers to a default state. */
static void
epoch_nvr_reset(nvr_t *nvr)
{
    /* Clear the NVRAM. */
    memset(nvr->regs, 0xff, nvr->size);
    /* Reset the RTC registers. */
    memset(nvr->regs, 0x00, 0xc);
    nvr->regs[epoch_nvr_CONTROL] = 0;
}

static void
epoch_nvr_init(epoch_t *epoch)
{
    nvr_t* nvr = &epoch->nvr;
    /* This is machine specific. */
    nvr->size = 0x200;
    nvr->irq  = -1;
    /* Set up any local handlers here. */
    nvr->reset = epoch_nvr_reset;
    nvr->start = epoch_nvr_start;
    nvr->tick  = epoch_nvr_tick;
    /* Initialize the actual NVR. */
    nvr_init(nvr);
    io_sethandler(0x0330, 0x10,
                  epoch_nvr_read, NULL, NULL, epoch_nvr_write, NULL, NULL, epoch);
    io_sethandler(0x0360, 2,
                  epoch_nvr_read, NULL, NULL, epoch_nvr_write, NULL, NULL, epoch);
    if (epoch_is_5535 | epoch_is_5550m) {
        io_sethandler(0x0368, 1,
                      epoch_nvr_read, NULL, NULL, epoch_nvr_write, NULL, NULL, epoch);
        io_sethandler(0x036A, 1,
                      epoch_nvr_read, NULL, NULL, epoch_nvr_write, NULL, NULL, epoch);
    }
}

/* Attribute to DAC index for monochrome text: index 0 = background, 2 =
   normal, 3 = highlighted.  The 5550's monochrome CRT draws light text (the
   adapter's amber pair 6/62) on black; the 5535-M's LCD is the light one, so
   its indices are the nearest DAC entries to a warm off-white background,
   that colour inverted, and the mid-tone of those two. */
static uint8_t ibm5550_attr_mono[16] = 
{
	0,6,6,62,0,0,0,0,0,0,0,0,0,0,0,0
};

static uint8_t ibm5535_attr_mono[16] = 
{
	55,8,8,7,0,0,0,0,0,0,0,0,0,0,0,0
};

// static uint8_t ps55_attr_color[16] = /* for video mode 0eh color character */
// {
// 	0x00,0x38,0x24,0x3c,0x12,0x3a,0x36,0x3e,0x09,0x39,0x2d,0x3d,0x1b,0x3b,0x3f,0x3f
// };

/* 12-bit DAC color palette for IBMJ Display Adapter with color monitor */
static uint8_t ps55_palette_color[64][3] = {
    { 0x00, 0x00, 0x00 },    { 0x00, 0x00, 0x2A },    { 0x00, 0x2A, 0x00 },    { 0x00, 0x2A, 0x2A },
    { 0x2A, 0x00, 0x00 },    { 0x2A, 0x00, 0x2A },    { 0x2A, 0x2A, 0x00 },    { 0x2A, 0x2A, 0x2A },
    { 0x00, 0x00, 0x15 },    { 0x00, 0x00, 0x3F },    { 0x00, 0x2A, 0x15 },    { 0x00, 0x2A, 0x3F },
    { 0x2A, 0x00, 0x15 },    { 0x2A, 0x00, 0x3F },    { 0x2A, 0x2A, 0x15 },    { 0x2A, 0x2A, 0x3F },
    { 0x00, 0x15, 0x00 },    { 0x00, 0x15, 0x2A },    { 0x00, 0x3F, 0x00 },    { 0x00, 0x3F, 0x2A },
    { 0x2A, 0x15, 0x00 },    { 0x2A, 0x15, 0x2A },    { 0x2A, 0x3F, 0x00 },    { 0x2A, 0x3F, 0x2A },
    { 0x00, 0x15, 0x15 },    { 0x00, 0x15, 0x3F },    { 0x00, 0x3F, 0x15 },    { 0x00, 0x3F, 0x3F },
    { 0x2A, 0x15, 0x15 },    { 0x2A, 0x15, 0x3F },    { 0x2A, 0x3F, 0x15 },    { 0x2A, 0x3F, 0x3F },
    { 0x15, 0x00, 0x00 },    { 0x15, 0x00, 0x2A },    { 0x15, 0x2A, 0x00 },    { 0x15, 0x2A, 0x2A },
    { 0x3F, 0x00, 0x00 },    { 0x3F, 0x00, 0x2A },    { 0x3F, 0x2A, 0x00 },    { 0x3F, 0x2A, 0x2A },
    { 0x15, 0x00, 0x15 },    { 0x15, 0x00, 0x3F },    { 0x15, 0x2A, 0x15 },    { 0x15, 0x2A, 0x3F },
    { 0x3F, 0x00, 0x15 },    { 0x3F, 0x00, 0x3F },    { 0x3F, 0x2A, 0x15 },    { 0x3F, 0x2A, 0x3F },
    { 0x15, 0x15, 0x00 },    { 0x15, 0x15, 0x2A },    { 0x15, 0x3F, 0x00 },    { 0x15, 0x3F, 0x2A },
    { 0x3F, 0x15, 0x00 },    { 0x3F, 0x15, 0x2A },    { 0x3F, 0x3F, 0x00 },    { 0x3F, 0x3F, 0x2A },
    { 0x15, 0x15, 0x15 },    { 0x15, 0x15, 0x3F },    { 0x15, 0x3F, 0x15 },    { 0x15, 0x3F, 0x3F },
    { 0x3F, 0x15, 0x15 },    { 0x3F, 0x15, 0x3F },    { 0x3F, 0x3F, 0x15 },    { 0x3F, 0x3F, 0x3F }
};

static video_timings_t timing_epoch_vid = 
{ .type = VIDEO_ISA, .write_b = 8, .write_w = 8, .write_l =  16, .read_b = 8, .read_w = 8, .read_l = 16 };

static void
epoch_reset(void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;

    epoch->parityarm     = 0;
    epoch->parityerror   = 0;
    epoch->parityforce   = 0;
    epoch->parityenabled = 1;
    memset(epoch->paritybad, 0, 0xA0000 >> 3);
    /* A hard reset is a power-on: only the soft reset a POST restart command
       issues (see epoch_misc_out's 0x36A/0xA1) leaves this set. */
    epoch->warmstart  = 0;
    epoch->resetarmed = 0;
    timer_disable(&epoch->pulse_timer);
    /* The 0x310-0x316 window un-hides the 0x40000-0x9FFFF range, and only
       the 5550's IPL uses it. The 5535-M always has that memory, and its IPL
       requires the first unbacked block to be at 0xA0000 (memory-size walk at
       F871C, error 0x6111), so it must not be hidden there.  The 3477-S's ROS
       walks the same range with a pattern test (F85FB), so it stays visible
       there too. */
    epoch->lowmemorydisabled = (epoch_is_5535 || epoch_is_3477 || epoch_is_5550m) ? 0 : 1;
    /* The 3477-S's IPL never opens the CRTC I/O through 3D2h, so force it on
       there; the parity latch stays reachable through the epoch_is_3477 term
       in epoch_parity_device_write(). */
    epoch->crtioenabled = epoch_is_3477 ? 1 : 0;
    /* The IPL reads 0x286 before programming the block and requires the two
       control bits to read as set then (FCE5B), so those power up set. */
    epoch->mem_ctrl = 0xc0;
    epoch->mem_cfg  = 0;
    epoch->genbank  = 0;
    epoch->dispctrl = 0;
    epoch->swtimer = 0;
    timer_disable(&epoch->swtimer_timer);
    /* The ROS page register is write-only and powers up on the boot page. */
    if (epoch_is_3477)
        epoch_rom_select(0);
    /* The video and attribute RAMs stay mapped (only the video output is gated
       by crtioenabled); unlike a disable, this also lets the parity latch see
       accesses to the device area, which the 5535-M's IPL tests. */
    // mem_mapping_disable(&epoch->cmap);
    // mem_mapping_disable(&epoch->vmap);
    // epoch->attrc[LV_CURSOR_COLOR]    = 0x0f;                   /* cursor color */
    epoch->crtc[LC_HORIZONTAL_TOTAL] = 103;    /* Horizontal Total */
    epoch->crtc[LC_VERTICAL_TOTAL]  = 26;    /* Vertical Total (These two must be set before the timer starts.) */
    epoch->crtmode = 0;
    epoch->plane_font = 0;
    epoch->vram_display_mask = EPOCH_MASK_CRAM;
    // epoch->plane_mask = 1;
    epoch->oddeven = 0;
    // epoch->memaddr_latch                  = 0;
    // epoch->attrc[LV_CURSOR_CONTROL]  = 0x13; /* cursor options */
    // epoch->attr_palette_enable       = 0;    /* disable attribute generator */

    // epoch->attrc[LV_PAS_STATUS_CNTRL] = 0;
    // epoch->attrc[LV_PANNING] = 0;
    
    /* Set internal color palette registers */
    for (uint16_t i = 0; i < 16; i++) {
        epoch->egapal[i] = epoch_is_5535 ? ibm5535_attr_mono[i] : ibm5550_attr_mono[i];
    }
    /* Set color palette for video output */
    for (uint16_t i = 0; i < 64; i++) {
        epoch->vgapal[i].r = ps55_palette_color[i & 0x3F][0];
        epoch->vgapal[i].g = ps55_palette_color[i & 0x3F][1];
        epoch->vgapal[i].b = ps55_palette_color[i & 0x3F][2];
        epoch->pallook[i]  = makecol32((epoch->vgapal[i].r & 0x3f) * 4, (epoch->vgapal[i].g & 0x3f) * 4, (epoch->vgapal[i].b & 0x3f) * 4);
    }
    
    epoch_fontcard_set_page(epoch, 0);
    /* The 3477's font ROM window always appears. */
    if (!epoch_is_3477) {
        epoch->fontcard_enabled = 0;
        mem_mapping_disable(&epoch->fontcard_map);
    }

    if (epoch->uart[0] != NULL)
        serial_remove(epoch->uart[0]);
    if (epoch->uart[1] != NULL)
        serial_remove(epoch->uart[1]);

    epoch_log("epoch_reset done.\n");
}

/* ---- Optional kanji font card ------------------------------------------
   The card holds a page ROM behind a 32 KB RAM window at F0000h; the guest
   selects a page and reads glyphs from this window. Page 0 is the page the
   IPL sums: after clearing F000:0000 it wants the 32 KB 16-bit word sum to
   be 1. Note what is *not* done here: IBMBIO also compares F000:0000..000F
   with a constant in its own segment (0540:8083), but a real card's page 0
   holds the pointer table's entries for cells 0..7 there, so that compare
   cannot pass on real 5535-M and is intended to protect glyphs[0..7]. */
#if 0
static void
epoch_fontcard_fix_page(uint8_t *page, uint32_t index)
{
    uint32_t i;
    uint16_t sum;
    uint8_t  first = page[0];

    if (index != 0)
        return;

    page[0] = 0x00;
    sum     = 0;
    for (i = 0; i < EPOCH_FONTCARD_WIN_SIZE; i += 2)
        sum += (uint16_t) (page[i] | (page[i + 1] << 8));
    page[0] = first;
    if (sum == 1)
        return;

    epoch_log("font card: page 0 sum %04X, repaired\n", sum);
    page[0] = 0x00;
    sum     = 0;
    for (i = 0; i < EPOCH_FONTCARD_WIN_SIZE; i += 2)
        sum += (uint16_t) (page[i] | (page[i + 1] << 8));
    /* Replace the last word so the whole page sums to exactly 1. */
    sum -= (uint16_t) (page[EPOCH_FONTCARD_WIN_SIZE - 2]
                     | (page[EPOCH_FONTCARD_WIN_SIZE - 1] << 8));
    sum  = (uint16_t) (1 - sum);
    page[EPOCH_FONTCARD_WIN_SIZE - 2] = sum & 0xff;
    page[EPOCH_FONTCARD_WIN_SIZE - 1] = sum >> 8;
    page[0] = first;
}
#endif
static void
epoch_fontcard_set_page(epoch_t *epoch, uint32_t page)
{
    uint32_t offset;

    if ((epoch->fontcard_rom == NULL) || (epoch->fontcard_rom_size == 0))
        return;
    if (epoch->fontcard_pages != 0)
        page %= epoch->fontcard_pages;
    epoch->fontcard_page = page;
    offset               = page * EPOCH_FONTCARD_WIN_SIZE;
    if (offset + EPOCH_FONTCARD_WIN_SIZE <= epoch->fontcard_rom_size)
        epoch->fontcard_win = &epoch->fontcard_rom[offset];
    else
        epoch->fontcard_win = &epoch->fontcard_rom[0];

    epoch_log("%04X:%04X Font set page: %02X\n", cs >> 4, cpu_state.pc, page);
}

static uint8_t
epoch_fontcard_readb(uint32_t addr, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    if (epoch->fontcard_win == NULL)
        return 0xff;
    addr &= EPOCH_FONTCARD_WIN_SIZE - 1;
    cycles -= EPOCH_FONTCARD_DELAY;
    return epoch->fontcard_win[addr];
}

static uint16_t
epoch_fontcard_readw(uint32_t addr, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    if (epoch->fontcard_win == NULL)
        return 0xffff;
    addr &= EPOCH_FONTCARD_WIN_SIZE - 1;
    cycles -= EPOCH_FONTCARD_DELAY;
    return (uint16_t) (epoch->fontcard_win[addr]
        | (epoch->fontcard_win[(addr + 1) & (EPOCH_FONTCARD_WIN_SIZE - 1)] << 8));
}

static void
epoch_fontcard_writeb(uint32_t addr, uint8_t val, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;

    if (epoch->fontcard_win == NULL)
        return;
    addr &= EPOCH_FONTCARD_WIN_SIZE - 1;
    cycles -= EPOCH_FONTCARD_DELAY;
    if (epoch_is_3477) {
        /* The 3477 boot clears F000h through the card window even though the
           card is ROM here; the clearing must not destroy the font. A write
           also means IBMBIO is switching the card in, so drop the IPL's
           private generator. */
        epoch->plane_font = 0;
        return;
    }
    /* Writing 2 to the first byte is IBMBIO's "serve" command; re-serving
       page 0 keeps the signature comparison it does right after reading a
       stable place. <-- This failed the RNA test on 5535.
       DOS K3.4 has a code table modification for the old 5535 font ROM that has JIS 1983 order.
       In this version, IBMBIO checks data in page 2 to confirm the revision of ROM.  */
    // if ((addr == 0) && (val == 0x02)) {
    //     epoch_fontcard_set_page(epoch, 0);
    //     return;
    // }
    /* The low 16 bytes are the page latch: the guest selects a page by writing
       the page number at the matching offset (seg0540:7F0D, "mov [bx],bl" with
       bx == bl). Requiring val == addr keeps unrelated memory writes out (the
       IPL's walk only touches F000:0000 and F000:7FFF). <-- This failed the RNA test on 5535. */
 //   if ((addr <= 15) && (val == addr)) {
        epoch_fontcard_set_page(epoch, val);
    //     return;
    // }
    // if (addr < 2)
    //     epoch->fontcard_win[addr] = val;
}

static void
epoch_fontcard_writew(uint32_t addr, uint16_t val, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    if (epoch->fontcard_win == NULL)
        return;
    addr &= EPOCH_FONTCARD_WIN_SIZE - 1;
    cycles -= EPOCH_FONTCARD_DELAY;
    if (epoch_is_3477) {
        epoch->plane_font = 0;
        return;
    }
    // epoch->fontcard_win[addr] = val & 0xff;
    // epoch->fontcard_win[(addr + 1) & (EPOCH_FONTCARD_WIN_SIZE - 1)] = val >> 8;
}

/* 0x164 reports whether the card accepted the last command, and which one:
   the IPL reads it right after writing 0x160 and needs 0xFF, while IBMBIO
   looks for 0xFD after a 0x16A write and 0xFE after a 0x168 write. */
static uint8_t
epoch_fontcard_in(uint16_t port, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    uint8_t  ret   = 0xff;

    /* Return the magic code if the card is enabled via port 0x168-16A.
       This prevents DOS from reading the wrong font card. */
    if (port == 0x164 && epoch->fontcard_enabled) {
        switch (epoch->fontcard_io) {
            case EPOCH_FONTCARD_IO_FONT24:
                ret = 0xfe; /* Font 24 card is installed */
                break;
            case EPOCH_FONTCARD_IO_FONT16:
                ret = 0xfd; /* Font 16 card is installed */
                break;
            default:
                ret = 0xff;
                break;
        }
    }
    // epoch_log("%04X:%04X Font In %02X: %02X\n", cs >> 4, cpu_state.pc, port, ret);
    return ret;
}

static void
epoch_fontcard_out(uint16_t port, uint8_t val, void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;
    // epoch_log("%04X:%04X Font Out %02X: %02X\n", cs >> 4, cpu_state.pc, port, val);

    switch (port) {
        case 0x160:
            /* Disable Font Card mapping */
            mem_mapping_disable(&epoch->fontcard_map);
            epoch->fontcard_enabled = 0;
            break;
        case 0x168:
            /* Enable Font 24 card or 5535-M font */
            if (epoch->fontcard_io == EPOCH_FONTCARD_IO_FONT24) {
                mem_mapping_enable(&epoch->fontcard_map);
                epoch->fontcard_enabled = 1;
            }
            break;
        case 0x16a:
            /* Enable Font 16 card */
            if (epoch->fontcard_io == EPOCH_FONTCARD_IO_FONT16) {
                mem_mapping_enable(&epoch->fontcard_map);
                epoch->fontcard_enabled = 1;
            }
            break;
        default:
            break;
    }
}

static void
epoch_fontcard_init(epoch_t *epoch)
{
    FILE       *fp;
    size_t      fsize;
    const char *path;

    if (epoch_is_3477) {
        /* Page 0 of carries the model letter the ROS compares. */
        path                     = EPOCH_FONTCARD_ROM_PATH_FNT1;
        epoch->fontcard_rom_size = EPOCH_FONTCARD_ROM_SIZE_3477;
        epoch->fontcard_rom      = calloc(1, epoch->fontcard_rom_size);
        if (epoch->fontcard_rom == NULL)
            return;
        fsize = 0;
        fp    = rom_fopen(EPOCH_FONTCARD_ROM_PATH_FNT1, "rb");
        if (fp != NULL) {
            fsize += fread(epoch->fontcard_rom, 1, EPOCH_FONTCARD_ROM_SIZE, fp);
            fclose(fp);
        }
        fp = rom_fopen(EPOCH_FONTCARD_ROM_PATH_FNT2, "rb");
        if (fp != NULL) {
            fsize += fread(&epoch->fontcard_rom[EPOCH_FONTCARD_ROM_SIZE], 1,
                           EPOCH_FONTCARD_ROM_SIZE, fp);
            fclose(fp);
        }
        epoch->fontcard_io = EPOCH_FONTCARD_IO_FONT24;
    } else {
        if (epoch_is_5535) {
            path = epoch->fontcard_isnew ? EPOCH_FONTCARD_ROM_PATH_NEW
                                         : EPOCH_FONTCARD_ROM_PATH_OLD;
            /* Somehow, 5535 uses the same with the Font 24. 
               DOS K3.3 and K3.4 has a special code for it. */
            epoch->fontcard_io = EPOCH_FONTCARD_IO_FONT24;
        } else if (epoch_is_5550m) {
            path = EPOCH_FONTCARD_ROM_PATH_5550M;
            epoch->fontcard_io = EPOCH_FONTCARD_IO_FONT24;
        } else {
            switch (epoch->fontcard_charset) {
                case EPOCH_FONTCARD_CHARSET_KJ16:
                    path = EPOCH_FONTCARD_ROM_PATH_K16;
                    epoch->fontcard_io = EPOCH_FONTCARD_IO_FONT16;
                    break;
                case EPOCH_FONTCARD_CHARSET_KJ24:
                    path = EPOCH_FONTCARD_ROM_PATH_K24;
                    epoch->fontcard_io = EPOCH_FONTCARD_IO_FONT24;
                    break;
                case EPOCH_FONTCARD_CHARSET_KJ52:
                    path = EPOCH_FONTCARD_ROM_PATH_K52;
                    epoch->fontcard_io = EPOCH_FONTCARD_IO_FONT24;
                    break;
                case EPOCH_FONTCARD_CHARSET_HANS:
                    path = EPOCH_FONTCARD_ROM_PATH_P24;
                    epoch->fontcard_io = EPOCH_FONTCARD_IO_FONT24;
                    break;
                default:  /* No font card installed. */
                    epoch->fontcard_io = EPOCH_FONTCARD_IO_NONE;
                    return;
            }
        }

        fp = rom_fopen(path, "rb");
        if (fp == NULL) {
            epoch->fontcard_io = EPOCH_FONTCARD_IO_NONE;
            return; /* No font card installed. */
        }
        epoch->fontcard_rom_size = EPOCH_FONTCARD_ROM_SIZE;
        epoch->fontcard_rom      = calloc(1, epoch->fontcard_rom_size);
        fsize = fread(epoch->fontcard_rom, 1, epoch->fontcard_rom_size, fp);
        fclose(fp);
    }

    if (fsize < EPOCH_FONTCARD_WIN_SIZE) {
        free(epoch->fontcard_rom);
        epoch->fontcard_rom = NULL;
        epoch->fontcard_io = EPOCH_FONTCARD_IO_NONE;
        return;
    }
    epoch->fontcard_pages = (uint32_t) (fsize / EPOCH_FONTCARD_WIN_SIZE);
    // epoch_fontcard_fix_page(epoch->fontcard_rom, 0);

    mem_mapping_add(&epoch->fontcard_map, EPOCH_FONTCARD_WIN_ADDR,
                    EPOCH_FONTCARD_WIN_SIZE, epoch_fontcard_readb,
                    epoch_fontcard_readw, NULL, epoch_fontcard_writeb,
                    epoch_fontcard_writew, NULL, NULL, MEM_MAPPING_EXTERNAL,
                    epoch);
    io_sethandler(0x160, 0x000b, epoch_fontcard_in, NULL, NULL,
                  epoch_fontcard_out, NULL, NULL, epoch);

    epoch_log("font card: %s, %u pages installed\n", path, epoch->fontcard_pages);
}

/* The video device is shared by the 5550, the 5535-M and the 3477-S; each
   machine fills in its own panel/font setup and board windows first, then
   the common initialisation runs. */
static void
epoch_ibm5550_init(epoch_t *epoch)
{
    const int com1 = machine_get_config_int("com1");
    const int com2 = machine_get_config_int("com2");
    /* The 5550's CRT is either 16- or 24-dot, and the kanji font card is a
       switch option installed only when its ROM image is present. */
    epoch->font24           = device_get_config_int("model");
    epoch->fontcard_charset = device_get_config_int("font");
    epoch->fontcard_enabled = (epoch->fontcard_charset != EPOCH_FONTCARD_CHARSET_NONE);
    if (epoch->fontcard_enabled)
        epoch_fontcard_init(epoch);
        
    if (com1)
        epoch->uart[0] = device_add(&ns8250_device);
    if (com2) {
        serial_set_next_inst(1);/* COM1 may not exist. */
        epoch->uart[1] = device_add(&ns8250_device);
    }
}

static void
epoch_ibm5550m_init(epoch_t *epoch)
{
    const int com2 = machine_get_config_int("com2");

    epoch->font24 = EPOCH_CONFIG_MONO24;
    epoch_fontcard_init(epoch);

    /* Only the 5535-M has the memory configuration block at 0x280-0x28A. */
    io_sethandler(0x280, 0x000B,
                  epoch_misc_in, NULL, NULL, epoch_misc_out, NULL, NULL, epoch);

    /* The real 5550-M returns this value at 0x284 */
    epoch->mem_present = 0xfffe;

    io_sethandler(0x0390, 0x0006, epoch_misc_in, NULL, NULL,
                  epoch_misc_out, NULL, NULL, epoch);

    /* 5550-M/P remaps 0xA0000-FFFFF to 0x40000-9FFFF (when the low 256K is disabled.) */
    mem_mapping_set_addr(&ram_mid_mapping, 0x40000, 0x60000);
    mem_mapping_disable(&ram_mid_mapping);
    
    epoch->uart[0] = device_add(&ns8250_device);
    if (com2)
        epoch->uart[1] = device_add(&ns8250_device);
}

static void
epoch_ibm5535_init(epoch_t *epoch)
{
    /* The 5535-M has only the 16-dot monochrome LCD model, so it has no font
       selection, and it always carries the kanji font card. */
    epoch->fontcard_isnew = device_get_config_int("font");
    epoch_fontcard_init(epoch);

    /* Only the 5535-M has the memory configuration block at 0x280-0x28A. */
    io_sethandler(0x280, 0x000B,
                  epoch_misc_in, NULL, NULL, epoch_misc_out, NULL, NULL, epoch);
    /* One 128 KB block per bitmap bit; the IPL walks the bits that are
       clear, so a present block is a zero bit. */
    epoch->mem_present = (uint16_t) ~((1u << (mem_size >> 7)) - 1u);

    /* Only the 5535-M's IPL uses the status register file at 0x368/0x36A. */
    // io_sethandler(0x368, 0x0003,
    //               epoch_misc_in, NULL, NULL, epoch_misc_out, NULL, NULL, epoch);
    
    epoch->uart[0] = device_add(&ns8250_device);
}

static void
epoch_ibm3477_init(epoch_t *epoch)
{
    /* The 3477-S panel is a fixed 24-dot unit with the two-chip card. */
    epoch->font24           = EPOCH_CONFIG_MONO24;
    epoch->fontcard_enabled = 1;
    epoch_fontcard_init(epoch);

    /* The 3477-S's ROS round-trips a pattern through E1000-EFFFFh,
       so that range is RAM there instead of open bus. */
    epoch->hiram = calloc(1, EPOCH_HIRAM_SIZE);
    epoch->gen   = calloc(1, EPOCH_GEN_BANKS * EPOCH_GEN_SIZE);
    /* Optional dump of the display's auxiliary fonts. */
    FILE *fp = fopen(EPOCH_FONTCARD_AUX_PATH_3477, "rb");
    if (fp != NULL) {
        (void) !fread(epoch->gen, 1, EPOCH_GEN_BANKS * EPOCH_GEN_SIZE, fp);
        fclose(fp);
    }
    mem_mapping_add(&epoch->hiram_map, EPOCH_HIRAM_BASE, EPOCH_HIRAM_SIZE,
        epoch_hiram_readb, epoch_hiram_readw, NULL,
        epoch_hiram_writeb, epoch_hiram_writew, NULL, NULL, MEM_MAPPING_EXTERNAL, epoch);

    /* The 3477-S also answers the CRTC block at 0x2D0, selects the system ROS pages
       at 0x390, and the character generator bank/display plane at 0x400. */
    io_sethandler(0x02d0, 0x0020, epoch_mirror_inb, epoch_mirror_inw, NULL,
                  epoch_mirror_outb, epoch_mirror_outw, NULL, epoch);
    io_sethandler(0x0390, 0x0001, epoch_misc_in, NULL, NULL,
                  epoch_misc_out, NULL, NULL, epoch);
    io_sethandler(0x0400, 0x0001, epoch_misc_in, NULL, NULL,
                  epoch_misc_out, NULL, NULL, epoch);
}

/* Display timing, memory and the ports every one of the three machines has. */
static void
epoch_common_init(epoch_t *epoch)
{
    epoch->monitor = video_monitor_pending;
    video_inform_card(&epoch->timing, &timing_epoch_vid, VIDEO_FLAG_TYPE_NONE, epoch->monitor);
    video_update_timing();

    epoch->dispontime  = 1000ull << 32;
    epoch->dispofftime = 1000ull << 32;

    if (epoch->font24)
        epoch->pixelclock = EPOCH_PIXELCLOCK24;
    else
        epoch->pixelclock = EPOCH_PIXELCLOCK16;

    epoch->vram      = calloc(1, 256 * 1024);
    epoch->cram      = calloc(1, 4 * 1024);
    epoch->paritybad = calloc(1, 0xA0000 >> 3);

    epoch->epochconst = (uint64_t) ((cpuclock / epoch->pixelclock) * (double) (1ull << 32));

    mem_mapping_add(&epoch->paritymap, 0, 0xA0000, epoch_parity_readb, epoch_parity_readw, NULL,
        epoch_parity_writeb, epoch_parity_writew, NULL, NULL, MEM_MAPPING_CACHE, epoch);
    mem_mapping_add(&epoch->vmap, 0xA0000, 0x40000, NULL, epoch_vram_readw, NULL,
        epoch_vram_writeb, epoch_vram_writew, NULL, NULL, MEM_MAPPING_EXTERNAL, epoch);
    mem_mapping_add(&epoch->cmap, 0xE0000, 0x1000, epoch_cram_readb, epoch_cram_readw, NULL,
        epoch_cram_writeb, epoch_cram_writew, NULL, NULL, MEM_MAPPING_EXTERNAL, epoch);

    io_sethandler(0x44, 0x0001,
                  epoch_misc_in, NULL, NULL, epoch_misc_out, NULL, NULL, epoch);
    io_sethandler(0xA0, 0x0008,
                  epoch_misc_in, NULL, NULL, epoch_misc_out, NULL, NULL, epoch);
    io_sethandler(0x310, 0x0008,
                  epoch_misc_in, NULL, NULL, epoch_misc_out, NULL, NULL, epoch);
    io_sethandler(0x3d0, 0x0020,
                  epoch_inb, epoch_inw, NULL, epoch_outb, epoch_outw, NULL, epoch);
    io_sethandler(0x2ff, 0x0001,
                  NULL, NULL, NULL, epoch_misc_out, NULL, NULL, epoch);
    io_sethandler(0x3ff, 0x0001,
                  NULL, NULL, NULL, epoch_misc_out, NULL, NULL, epoch);

    epoch_reset(epoch);
    
    timer_add(&epoch->timer, epoch_poll, epoch, 1);
    timer_add(&epoch->pulse_timer, epoch_pulse_timer, epoch, 0);
    timer_add(&epoch->swtimer_timer, epoch_swtimer_callback, epoch, 0);

    epoch_nvr_init(epoch);
}

static void *
epoch_init(UNUSED(const device_t *info))
{
    epoch_t *epoch  = calloc(1, sizeof(epoch_t));
    epoch->testmode = device_get_config_int("testmode");

    if (epoch_is_3477)
        epoch_ibm3477_init(epoch);
    else if (epoch_is_5535)
        epoch_ibm5535_init(epoch);
    else if (epoch_is_5550m)
        epoch_ibm5550m_init(epoch);
    else
        epoch_ibm5550_init(epoch);

    epoch_common_init(epoch);

    return epoch;
}

static void
epoch_close(void *priv)
{
    epoch_t *epoch = (epoch_t *) priv;

    /* dump mem for debug */
#ifdef ENABLE_EPOCH_LOG
    FILE *fp;
    fp = fopen("epoch_cram.dmp", "wb");
    if (fp != NULL) {
        fwrite(epoch->cram, EPOCH_SIZE_CRAM, 1, fp);
        fclose(fp);
    }
    fp = fopen("epoch_vram.dmp", "wb");
    if (fp != NULL) {
        fwrite(epoch->vram, EPOCH_SIZE_VRAM, 1, fp);
        fclose(fp);
    }
    // fp = fopen("epoch_attrpal.dmp", "wb");
    // if (fp != NULL) {
    //     fwrite(epoch->attrc, 32, 1, fp);
    //     fclose(fp);
    // }
    fp = fopen("epoch_daregs.txt", "w");
    if (fp != NULL) {
            fprintf(fp, "3d8(crtmode) %02X\n", epoch->crtmode);
        // for (uint8_t i = 0; i < 0x10; i++)
        //     fprintf(fp, "3e1(ioctl) %02X: %4X %d\n", i, epoch->ioctl[i], epoch->ioctl[i]);
        // for (uint8_t i = 0; i < 0x20; i++)
        //     fprintf(fp, "3e3(fctl)  %02X: %4X %d\n", i, epoch->fctl[i], epoch->fctl[i]);
        for (uint8_t i = 0; i < 0x20; i++)
            fprintf(fp, "3e5(crtc)  %02X: %4X %d\n", i, epoch->crtc[i], epoch->crtc[i]);
        // for (uint8_t i = 0; i < 0x40; i++)
        //     fprintf(fp, "3e8(attr)  %02X: %4X %d\n", i, epoch->attrc[i], epoch->attrc[i]);
        // for (uint8_t i = 0; i < 0x10; i++)
        //     fprintf(fp, "3eb(gcr)   %02X: %4X\n", i, epoch->gdcreg[i]);
        // for (uint8_t i = 0; i < 0x20; i++) {
        //     fprintf(fp, "vp         %02X: %4X %4X %4X %4X\n", i, 
        //         epoch->crtc_vpreg[0 + i], epoch->crtc_vpreg[0x20 + i], epoch->crtc_vpreg[0x40 + i], epoch->crtc_vpreg[0x60 + i]);
        // }
        fclose(fp);
    }
    fp = fopen("ram_low.dmp", "wb");
    if (fp != NULL) {
        fwrite(ram, 0x40000, 1, fp);
        fclose(fp);
    }
    epoch_log("closed %04X:%04X AX=%04X BX=%04X CX=%04X DX=%04X ES=%04X DI=%04X DS=%04X SI=%04X\n",
          cs >> 4, cpu_state.pc, AX, BX, CX, DX, ES, DI, DS, SI);
    epoch_log("PIC IRR=%02X ISR=%02X IMR=%02X ICW1=%02X ICW2=%02X ICW3=%02X ICW4=%02X OCW2=%02X OCW3=%02X\n",
          pic.irr, pic.isr, pic.imr, pic.icw1, pic.icw2, pic.icw3, pic.icw4, pic.ocw2, pic.ocw3);
#endif
    free(epoch->gen);
    free(epoch->cram);
    free(epoch->vram);
    free(epoch->hiram);
    free(epoch->paritybad);
    free(epoch->fontcard_rom);
    // free(epoch->changedvram);
    free(epoch);
}

static void
epoch_speed_changed(void *priv)
{
    epoch_t *epoch    = (epoch_t *) priv;
    epoch->epochconst = (uint64_t) ((cpuclock / epoch->pixelclock) * (double) (1ull << 32));
    epoch_recalctimings(epoch);
}

static void
epoch_force_redraw(void *priv)
{
    epoch_t *epoch      = (epoch_t *) priv;
    epoch->fullchange = epoch->monitor->mon_changeframecount;
}

static void
pit_irq6_timer(int new_out, int old_out, UNUSED(void *priv))
{
    // epoch_log("%04X:%04X IRQ6 Timer triggered.\n", cs >> 4, cpu_state.pc);
    if (new_out && !old_out)
        picint(EPOCH_IRQ6_BIT);

    if (!new_out)
        picintc(EPOCH_IRQ6_BIT);
}

/* Counter 0 output: keep the DRAM refresh on the rising edge, and cascade a clock
   pulse to counter 1 on the falling edge (counter 0 -> counter 1 -> IRQ6). This
   gives the 50 ms software timer from the 1 ms counter 0 rate. */
static void
pit_ibm5550_ctr0(int new_out, int old_out, void *priv)
{
    pit_refresh_timer_xt(new_out, old_out, priv);

    if (!new_out && old_out)
        ctr_clock(priv, TIMER_CTR_1);
}

static pit_t *
pit_ibm5550_init(void)
{
    void *pit;

    pit_intf_t *pit_intf = &pit_devs[0];

    pit       = device_add(&i8253_device);
    *pit_intf = pit_classic_intf;

    pit_intf->data = pit;

    for (uint8_t i = 0; i < 3; i++) {
        pit_intf->set_gate(pit_intf->data, i, 1);
        pit_intf->set_using_timer(pit_intf->data, i, 1);
    }
    /* Counter 1 is clocked by counter 0's output (cascade), not by
       the PIT timer, so it must not use the internal timer clock. */
    pit_intf->set_using_timer(pit_intf->data, TIMER_CTR_1, 0);

    pit_intf->set_out_func(pit_intf->data, TIMER_CTR_1, pit_irq6_timer);
    pit_intf->set_out_func(pit_intf->data, TIMER_CTR_0, pit_ibm5550_ctr0);
    pit_intf->set_out_func(pit_intf->data, TIMER_CTR_2, pit_speaker_timer);
    pit_intf->set_load_func(pit_intf->data, TIMER_CTR_2, speaker_set_count);

    pit_intf->set_gate(pit_intf->data, TIMER_CTR_2, 0);

    return pit;
}

/* The 3477-S needs a timer but must not have the 5550's software one: that is
   counter 1's output driving the 8259's line 6, and the 3477-S uses that line
   for the chip's own interrupt controller instead. Only the refresh counter
   and the speaker are wired up here. */
static pit_t *
pit_ibm3477_init(void)
{
    void *pit;

    pit_intf_t *pit_intf = &pit_devs[0];

    pit       = device_add(&i8253_device);
    *pit_intf = pit_classic_intf;

    pit_intf->data = pit;

    for (uint8_t i = 0; i < 3; i++) {
        pit_intf->set_gate(pit_intf->data, i, 1);
        pit_intf->set_using_timer(pit_intf->data, i, 1);
    }
    pit_intf->set_using_timer(pit_intf->data, TIMER_CTR_1, 0);

    pit_intf->set_out_func(pit_intf->data, TIMER_CTR_0, pit_refresh_timer_xt);
    pit_intf->set_out_func(pit_intf->data, TIMER_CTR_2, pit_speaker_timer);
    pit_intf->set_load_func(pit_intf->data, TIMER_CTR_2, speaker_set_count);

    pit_intf->set_gate(pit_intf->data, TIMER_CTR_2, 0);

    return pit;
}

static const device_config_t epoch_5550_config[] = {
    // clang-format off
    {
        .name        = "font",
        .description = "Font",
        .type        = CONFIG_SELECTION,
        .default_int = EPOCH_FONTCARD_CHARSET_NONE,
        .selection   = {
            {
                .description = "None",
                .value = EPOCH_FONTCARD_CHARSET_NONE
            },
            {
                .description = "Japanese (Font 16)",
                .value = EPOCH_FONTCARD_CHARSET_KJ16
            },
            {
                .description = "Japanese (Font 24)",
                .value = EPOCH_FONTCARD_CHARSET_KJ24
            },
            {
                .description = "Japanese (5250 Emulation)",
                .value = EPOCH_FONTCARD_CHARSET_KJ52
            },
            {
                .description = "Simplified Chinese (Font 24)",
                .value = EPOCH_FONTCARD_CHARSET_HANS
            },
            { .description = "" }
        }
    },
    {
        .name        = "model",
        .description = "Model",
        .type        = CONFIG_SELECTION,
        .default_int = EPOCH_CONFIG_MONO24,
        .selection   = {
            {
                .description = "A (Font 16)",
                .value = EPOCH_CONFIG_MONO16
            },
            {
                .description = "B (Font 24)",
                .value = EPOCH_CONFIG_MONO24
            },
            { .description = "" }
        }
    },
    {
        .name = "com1", .description = "Async adapter (COM1)", .type = CONFIG_BINARY,
        .default_int = 0
    },
    {
        .name = "com2", .description = "Async adapter (COM2)", .type = CONFIG_BINARY,
        .default_int = 0
    },
    {
        .name        = "testmode",
        .description = "Test mode",
        .type        = CONFIG_BINARY,
        .default_int    = 0,
        .selection      = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t ibm5550_device = {
    .name          = "IBM 5551 System Unit",
    .internal_name = "ibm5550",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = epoch_init,
    .close         = epoch_close,
    .reset         = epoch_reset,
    .available     = NULL,
    .speed_changed = epoch_speed_changed,
    .force_redraw  = epoch_force_redraw,
    .config        = epoch_5550_config
};

int
machine_xt_ibm5550_init(const machine_t *model)
{
    int ret;

    /* The planar video RAM sits on the 16-bit local bus, not behind the ISA
       byte conversion, and only takes word writes. */
    xtce_isa_base = 0xf0000;

    ret = bios_load_linear("roms/machines/ibm5550/ipl5550.rom",
                           0x000fc000, 16384, 0);

    if (bios_only || !ret)
        return ret;

    /* */
    epoch_is_5535 = 0;
    epoch_is_5550m = 0;
    epoch_is_3477 = 0;

    device_add(&fdc_xt_5550_device);

    epochkbd_t *kbc = device_add(&kbc_epoch_device);
    
    machine_common_init_ex(model, MACHINE_NONSTANDARD_PIT);
    nmi_mask = 0;
    pit_ibm5550_init();

    device_add(&ibm5550_device);

    device_add(&lpt_port_device);

    if (mouse_type == MOUSE_TYPE_INTERNAL)
        epoch_mouse_init(kbc);

    return ret;
}

static const device_config_t epoch_5550m_config[] = {
    // clang-format off
    {
        .name = "com2", .description = "Async adapter (COM2)", .type = CONFIG_BINARY,
        .default_int = 0
    },
    {
        .name        = "testmode",
        .description = "Test mode",
        .type        = CONFIG_BINARY,
        .default_int    = 0,
        .selection      = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t ibm5550m_device = {
    .name          = "IBM 5550-M System Unit",
    .internal_name = "ibm5550m",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = epoch_init,
    .close         = epoch_close,
    .reset         = epoch_reset,
    .available     = NULL,
    .speed_changed = epoch_speed_changed,
    .force_redraw  = epoch_force_redraw,
    .config        = epoch_5550m_config
};

int
machine_xt_ibm5550m_init(const machine_t *model)
{
    int ret;

    /* The planar video RAM sits on the 16-bit local bus, not behind the ISA
       byte conversion, and only takes word writes. */
    xtce_isa_base = 0xf0000;

    ret = bios_load_interleaved("roms/machines/ibm5550m/23F2023.BIN",
                                "roms/machines/ibm5550m/23F2024.BIN",
                                0x000f8000, 32768, 0);

    if (bios_only || !ret)
        return ret;

    epoch_is_5535 = 0;
    epoch_is_5550m = 1;
    epoch_is_3477 = 0;

    device_add(&fdc_xt_5550_device);

    epochkbd_t *kbc = device_add(&kbc_epoch_device);

    machine_common_init_ex(model, MACHINE_NONSTANDARD_PIT);
    nmi_mask = 0;
    pit_ibm5550_init();

    device_add(&ibm5550m_device);

    device_add(&lpt_port_device);

    if (mouse_type == MOUSE_TYPE_INTERNAL)
        epoch_mouse_init(kbc);

    return ret;
}

static const device_config_t epoch_5535_config[] = {
    // clang-format off
    {
        .name        = "font",
        .description = "Font",
        .type        = CONFIG_SELECTION,
        .default_int = EPOCH_FONTCARD_ROM_NEW,
        .selection   = {
            {
                .description = "Old",
                .value = EPOCH_FONTCARD_ROM_OLD
            },
            {
                .description = "New",
                .value = EPOCH_FONTCARD_ROM_NEW
            },
            { .description = "" }
        }
    },
    {
        .name        = "testmode",
        .description = "Test mode",
        .type        = CONFIG_BINARY,
        .default_int    = 0,
        .selection      = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t ibm5535_device = {
    .name          = "IBM 5535 System Unit",
    .internal_name = "ibm5535",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = epoch_init,
    .close         = epoch_close,
    .reset         = epoch_reset,
    .available     = NULL,
    .speed_changed = epoch_speed_changed,
    .force_redraw  = epoch_force_redraw,
    .config        = epoch_5535_config
};

/* IBM Multistation 5535-M: a 286 on the 5550 planar, with a 32 KB IPL at
   F8000. Currently we reports no hard disk through port 0xA2 bit 7, which
   makes it skip the 0xE800 hard disk controller probe and its RAM test. */
int
machine_xt_ibm5535_init(const machine_t *model)
{
    int ret;

    ret = bios_load_interleaved("roms/machines/ibm5535/94X1301.BIN",
                                "roms/machines/ibm5535/94X1302.BIN",
                                0x000f8000, 32768, 0);

    if (bios_only || !ret)
        return ret;

    epoch_is_5535 = 1;
    epoch_is_5550m = 0;
    epoch_is_3477 = 0;

    device_add(&fdc_xt_5550_device);

    epochkbd_t *kbc = device_add(&kbc_epoch_device);

    machine_common_init_ex(model, MACHINE_NONSTANDARD_PIT);
    nmi_mask = 0;
    pit_ibm5550_init();

    device_add(&ibm5535_device);

    device_add(&lpt_port_device);

    if (mouse_type == MOUSE_TYPE_INTERNAL)
        epoch_mouse_init(kbc);

    return ret;
}

static const device_config_t epoch_3477_config[] = {
    // clang-format off
    {
        .name        = "testmode",
        .description = "Test mode",
        .type        = CONFIG_BINARY,
        .default_int    = 0,
        .selection      = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t ibm3477_device = {
    .name          = "IBM 3477-S System Unit",
    .internal_name = "ibm3477",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = epoch_init,
    .close         = epoch_close,
    .reset         = epoch_reset,
    .available     = NULL,
    .speed_changed = epoch_speed_changed,
    .force_redraw  = epoch_force_redraw,
    .config        = epoch_3477_config
};

/* 23F1930 (even bytes) and 23F1931 (odd bytes) interleave into a 64KB
   image whose halves are the two self-contained ROS pages the 0x390
   register selects between. */
static int
epoch_rom_pages_load(void)
{
    uint8_t *img;
    int      ret;

    if (bios_only)
        return rom_present("roms/machines/ibm3477/23F1930.BIN")
            && rom_present("roms/machines/ibm3477/23F1931.BIN");

    if (epoch_rom_pages != 0)
        return 1;

    img = malloc(0x10000);
    if (img == NULL)
        return 0;

    ret = rom_load_interleaved("roms/machines/ibm3477/23F1930.BIN",
                               "roms/machines/ibm3477/23F1931.BIN",
                               0, 0x10000, 0, img);
    if (ret) {
        epoch_rom_page[0] = malloc(0x8000);
        epoch_rom_page[1] = malloc(0x8000);
        if ((epoch_rom_page[0] != NULL) && (epoch_rom_page[1] != NULL)) {
            memcpy(epoch_rom_page[0], img, 0x8000);
            memcpy(epoch_rom_page[1], img + 0x8000, 0x8000);
            epoch_rom_pages = 2;
        } else {
            ret = 0;
        }
    }
    free(img);

    return ret;
}

/* IBM 3477-S: a cut-down Multistation on an 80186-12, with the 5550's
   display and keyboard but the chip's own timers, DMA and interrupt
   controller. The system ROS lives in the F8000 window. */
int
machine_xt_ibm3477_init(const machine_t *model)
{
    int ret;

    ret = epoch_rom_pages_load();

    if (bios_only || !ret)
        return ret;

    mem_mapping_add(&epoch_rom_map, 0xf8000, 0x8000,
                    epoch_rom_readb, epoch_rom_readw, NULL,
                    NULL, NULL, NULL, NULL,
                    MEM_MAPPING_EXTERNAL, NULL);
    epoch_rom_select(0);

    epoch_is_5535 = 0;
    epoch_is_5550m = 0;
    epoch_is_3477 = 1;

    device_add(&fdc_xt_5550_device);

    device_add_params(machine_get_kbc_device(machine), (void *) model->kbc_params);

    machine_common_init_ex(model, MACHINE_NONSTANDARD_PIT);
    nmi_mask = 0;
    pit_ibm3477_init();

    device_add(&ibm3477_device);

    device_add(&lpt_port_device);

    /* The floppy's completion reaches the CPU through the chip's controller:
       the line it reports on is taken over as the controller's INT2 input.
       Also 8018x board has no separate 8237: the chip's channel 0 carries
       the floppy's transfers, and channel 1 is wired to nothing here. */
    struct i8018x_pcb_t *pcb = device_add(&i8018x_pcb_device);
    i8018x_pcb_set_dma_channels(pcb, FDC_PRIMARY_DMA, -1);
    i8018x_pcb_set_irq_map(pcb, 1, 1); /* Keyboard */
    i8018x_pcb_set_irq_map(pcb, 4, 2); /* Floppy */

    return ret;
}
