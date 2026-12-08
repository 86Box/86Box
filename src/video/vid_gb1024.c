/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the Hercules Graphics Station GB1024: a TI
 *          TMS34010 graphics system processor, an Intel 82706 VGA and a
 *          Brooktree Bt473 RAMDAC on one ISA card, with 1 MB of VRAM
 *          shared by the VGA and the GSP.
 *
 *          Literature: Hercules Graphics Station GB1024 Owner's Manual,
 *          Edition 1.0, February 1990 (cited as "OM p. <page>");
 *          TMS34010 User's Guide, SPVU001A, 1988 (cited as
 *          "UG p. <printed> / PDF <page>"); Intel 82706 Video Graphics
 *          Array data sheet, 240194-002 (cited as "I706 p. <printed> /
 *          PDF <page>"); Brooktree Bt473 data sheet, L473001 Rev. I
 *          (cited as "BT p. <printed> / PDF <page>"); Toshiba 1M DRAM /
 *          1M VRAM data book, 1991, THM81000AS/AL data sheet (cited as
 *          "THM p. <printed> / PDF <page>").
 *
 * Authors: skiretic
 *
 *          Copyright 2026 skiretic.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/timer.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_vga.h>
#include <86box/vid_tms34010.h>
#include <86box/plat_unused.h>
#include "cpu.h"

#define GB1024_ROM       "roms/video/hercules/gb1024/gb1024_151s.bin"

#define GB1024_VRAM_SIZE (1 << 20)
#define GB1024_DRAM_SIZE (2 << 20)
/* On the plain board the 82706's 256 KB sit in the top quarter of the
   VRAM. The Hercules software expects VGA use to overwrite GSP memory
   from bit address 00600000h up, which is VRAM byte C0000h. */
#define GB1024_VGA_BASE  0xc0000
/* The 2 MB DRAM option replaces the memory mapper PALs (NMM0/NMM1 become
   MM0/MM1, OM p. 18) and no source gives its 82706 base. It is
   modeled as the bottom quarter, the mapper driving both of its address
   bits low. The top quarter is ruled out: the option's NOTINT_S mode file
   declares an offscreen workspace at bit address 00600000h, which the
   Windows 3.0 driver keeps drawing into while a full-screen DOS box
   shows. */
#define GB1024_VGA_BASE_DRAM 0x00000

/* The GSP's INCLK (UG p. 2-7) is modeled as the board's 60.000 MHz
   oscillator, the one that matches the -60 speed grade marked on the GSP;
   no trace to the GSP is documented. The core counts local clock periods,
   which run at INCLK / 8 (UG p. A-41 / PDF 612). */
#define GB1024_GSP_CLOCK (60000000ULL / 8ULL)

typedef struct gb1024_t {
    vga_t         vga;
    rom_t         bios_rom;

    uint8_t      *vram;
    uint8_t      *dram;
    tms34010_t   *gsp;
    void         *ramdac;

    mem_mapping_t fast_mapping;
    mem_mapping_t slow_mapping;

    uint8_t       reg_46e8;
    uint8_t       pos_102;
    uint8_t       clk_latch;
    uint8_t       pix_latch;
    uint8_t       vga_io_on;
    uint8_t       tiga_source;
    uint8_t       logged_command;

    pc_timer_t    line_timer;
    uint64_t      vclk;
    uint64_t      vclk_period;

    int           in_vblank;
    int           first_line;
} gb1024_t;

#ifdef ENABLE_GB1024_LOG
int gb1024_do_log = ENABLE_GB1024_LOG;

static void
gb1024_log(const char *fmt, ...)
{
    va_list ap;

    if (gb1024_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define gb1024_log(fmt, ...)
#endif

static void    gb1024_out(uint16_t addr, uint8_t val, void *priv);
static void    gb1024_update_vclk(gb1024_t *gb);
static uint8_t gb1024_in(uint16_t addr, void *priv);

/* Dot clock per clock code, bits 2-0 of the clock select latch. The
   frequencies are the ones the Hercules TEST program names for each code's
   mode. Codes 1, 3, 4, 5 and 7 match oscillators on the board; code 6 has
   none of its own and is taken as the 50.35 MHz one divided by 2. Which
   oscillator a code selects is modeled, as no schematic is available. The
   Hercules software uses code 2 to hand the display to the 82706, whose own
   clock inputs are not on this latch; code 0 is never written. The GSP's
   VCLK is the dot clock / 8 in every mode, the 82706's in code 2. */
static const uint32_t gb1024_dot_clock[8] = {
    0, 20000000, 0, 36000000, 44900000, 64000000, 25175000, 50350000
};

/* ------------------------------------------------------------------------
   Host side
   ------------------------------------------------------------------------ */

/* After reset the 82706 needs SETUP active, an I/O write of 1 to bit 0 of
   port 102h, then SETUP inactive; VGAEN then gates both its memory and its
   I/O response (I706 p. 4-620 / PDF 3, pins 30 and 31). The Hercules BIOS
   runs that sequence with 46E8h bit 4 as SETUP and bit 3 as VGAEN, and the
   Hercules BIOS and drivers clear bit 3 whenever they use the fast host
   data window at A0000h-AFFFFh (OM p. 24 lists the window). At POST the
   BIOS clears bit 3 and then looks for a second adapter by reading back
   the 3B4h and 3D4h CRTCs, which works only if the 82706 then leaves the
   I/O bus too.

   The 82706 reaches the shared VRAM only while RAMEN is active; inactive,
   its DRAM pins float so that another device can drive the memory (I706
   p. 4-620 / PDF 3, pin 28). The Hercules software sets the pixel size
   latch to a TIGA depth before it loads GSP code into the VRAM, and back
   to 0 before it uses the VGA. Its Windows 3.0 display VxD restores the
   GSP code and then clears A0000h with all four planes enabled. That code
   survives only if the clear does not reach the VRAM, so the latch is
   modeled as driving RAMEN. */
static void
gb1024_update_decode(gb1024_t *gb)
{
    svga_t *svga       = &gb->vga.svga;
    int     vga_active = gb->pos_102 && (gb->reg_46e8 & 0x08) && !(gb->reg_46e8 & 0x10);

    if (vga_active && !gb->vga_io_on) {
        io_sethandler(0x03a0, 0x0040, gb1024_in, NULL, NULL, gb1024_out, NULL, NULL, gb);
        gb->vga_io_on = 1;
    } else if (!vga_active && gb->vga_io_on) {
        io_removehandler(0x03a0, 0x0040, gb1024_in, NULL, NULL, gb1024_out, NULL, NULL, gb);
        gb->vga_io_on = 0;
    }

    if (vga_active && !gb->tiga_source)
        mem_mapping_enable(&svga->mapping);
    else
        mem_mapping_disable(&svga->mapping);
    svga->vga_enabled = vga_active;

    if (gb->reg_46e8 & 0x08)
        mem_mapping_disable(&gb->fast_mapping);
    else
        mem_mapping_enable(&gb->fast_mapping);
}

static void
gb1024_46e8_out(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    gb1024_t *gb = (gb1024_t *) priv;

    /* Bits 1 and 2 are written by the Hercules software (06h, 0Eh) with no
       known effect; they are kept as written. */
    gb->reg_46e8 = val;
    gb1024_update_decode(gb);
}

static void
gb1024_pos_out(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    gb1024_t *gb = (gb1024_t *) priv;

    if (!(gb->reg_46e8 & 0x10)) {
        gb1024_log("GB1024: port 102h write %02X outside setup ignored\n", val);
        return;
    }
    gb->pos_102 = val & 0x01;
    gb1024_update_decode(gb);
}

/* The Bt473 is the only DAC on the card, so it is the VGA's DAC too: the
   82706 holds only the DAC state register read at 3C7h and strobes the DAC
   for the other three ports (I706 p. 4-626 / PDF 9, note 1). RS2 comes from
   bit 3 of the clock select latch. */
static void
gb1024_out(uint16_t addr, uint8_t val, void *priv)
{
    gb1024_t *gb = (gb1024_t *) priv;

    if ((addr >= 0x03c6) && (addr <= 0x03c9))
        bt473_ramdac_out(addr, gb->clk_latch & 0x08, val, gb->ramdac, &gb->vga.svga);
    else {
        vga_out(addr, val, &gb->vga);
        /* A memory map select change in graphics register 6 moves and
           re-enables the svga mapping; RAMEN still decides whether the
           82706 has the VRAM. */
        if ((addr == 0x03cf) && ((gb->vga.svga.gdcaddr & 0x0f) == 6))
            gb1024_update_decode(gb);
        /* With clock code 2 the 82706's dot clock also drives VCLK. */
        else if ((addr == 0x03c2) && ((gb->clk_latch & 0x07) == 2))
            gb1024_update_vclk(gb);
    }
}

static uint8_t
gb1024_in(uint16_t addr, void *priv)
{
    gb1024_t *gb = (gb1024_t *) priv;

    if ((addr == 0x03c6) || (addr == 0x03c8) || (addr == 0x03c9))
        return bt473_ramdac_in(addr, gb->clk_latch & 0x08, gb->ramdac, &gb->vga.svga);

    return vga_in(addr, &gb->vga);
}

/* C7000h-C7CFFh is the GSP host data register, C7D00h host control,
   C7E00h host address low and C7F00h host address high (OM p. 24). The
   Hercules software uses all of C7000h-C7CFFh as data; only the xx00h
   offsets of the other three are documented, so the whole 256-byte page
   decodes to each. The host port sits on the ISA bus like the VGA memory,
   so every access to it, here and at A0000h, costs the bus time the card
   declares for its memory. */
static int
gb1024_slow_reg(uint32_t addr)
{
    switch ((addr >> 8) & 0x0f) {
        case 0x0d:
            return TMS34010_HOST_CONTROL;
        case 0x0e:
            return TMS34010_HOST_ADDRESS_L;
        case 0x0f:
            return TMS34010_HOST_ADDRESS_H;
        default:
            return TMS34010_HOST_DATA;
    }
}

/* A byte access drives one half of the 16-bit host port; A0 picks which.
   The GSP decides from LBL when a byte access starts a local cycle
   (UG p. 6-34 / PDF 127). */
static uint8_t
gb1024_host_readb(gb1024_t *gb, int reg, uint32_t addr)
{
    if (addr & 1)
        return tms34010_host_r(gb->gsp, reg, 0xff00) >> 8;

    return tms34010_host_r(gb->gsp, reg, 0x00ff) & 0xff;
}

static void
gb1024_host_writeb(gb1024_t *gb, int reg, uint32_t addr, uint8_t val)
{
    if (addr & 1)
        tms34010_host_w(gb->gsp, reg, val << 8, 0xff00);
    else
        tms34010_host_w(gb->gsp, reg, val, 0x00ff);
}

static uint16_t
gb1024_host_readw(gb1024_t *gb, int reg, uint32_t addr)
{
    if (addr & 1)
        return gb1024_host_readb(gb, reg, addr) | (gb1024_host_readb(gb, reg, addr + 1) << 8);

    return tms34010_host_r(gb->gsp, reg, 0xffff);
}

static void
gb1024_host_writew(gb1024_t *gb, int reg, uint32_t addr, uint16_t val)
{
    if (addr & 1) {
        gb1024_host_writeb(gb, reg, addr, val & 0xff);
        gb1024_host_writeb(gb, reg, addr + 1, val >> 8);
    } else
        tms34010_host_w(gb->gsp, reg, val, 0xffff);
}

static uint8_t
gb1024_slow_readb(uint32_t addr, void *priv)
{
    gb1024_t *gb = (gb1024_t *) priv;

    cycles -= video_timing_get(&gb->vga.svga.timing)->read_b;
    return gb1024_host_readb(gb, gb1024_slow_reg(addr), addr);
}

static uint16_t
gb1024_slow_readw(uint32_t addr, void *priv)
{
    gb1024_t *gb = (gb1024_t *) priv;

    cycles -= video_timing_get(&gb->vga.svga.timing)->read_w;
    return gb1024_host_readw(gb, gb1024_slow_reg(addr), addr);
}

static void
gb1024_slow_writeb(uint32_t addr, uint8_t val, void *priv)
{
    gb1024_t *gb = (gb1024_t *) priv;

    cycles -= video_timing_get(&gb->vga.svga.timing)->write_b;
    gb1024_host_writeb(gb, gb1024_slow_reg(addr), addr, val);
}

static void
gb1024_slow_writew(uint32_t addr, uint16_t val, void *priv)
{
    gb1024_t *gb = (gb1024_t *) priv;

    cycles -= video_timing_get(&gb->vga.svga.timing)->write_w;
    gb1024_host_writew(gb, gb1024_slow_reg(addr), addr, val);
}

/* OM p. 24 lists A0000h-AFFFFh as the fast host registers. The Hercules
   software streams whole blocks through it with the offset restarting at
   0 and relies on the GSP's address auto-increment, so every offset is
   taken as the host data register. */
static uint8_t
gb1024_fast_readb(uint32_t addr, void *priv)
{
    gb1024_t *gb = (gb1024_t *) priv;

    cycles -= video_timing_get(&gb->vga.svga.timing)->read_b;
    return gb1024_host_readb(gb, TMS34010_HOST_DATA, addr);
}

static uint16_t
gb1024_fast_readw(uint32_t addr, void *priv)
{
    gb1024_t *gb = (gb1024_t *) priv;

    cycles -= video_timing_get(&gb->vga.svga.timing)->read_w;
    return gb1024_host_readw(gb, TMS34010_HOST_DATA, addr);
}

static void
gb1024_fast_writeb(uint32_t addr, uint8_t val, void *priv)
{
    gb1024_t *gb = (gb1024_t *) priv;

    cycles -= video_timing_get(&gb->vga.svga.timing)->write_b;
    gb1024_host_writeb(gb, TMS34010_HOST_DATA, addr, val);
}

static void
gb1024_fast_writew(uint32_t addr, uint16_t val, void *priv)
{
    gb1024_t *gb = (gb1024_t *) priv;

    cycles -= video_timing_get(&gb->vga.svga.timing)->write_w;
    gb1024_host_writew(gb, TMS34010_HOST_DATA, addr, val);
}

/* ------------------------------------------------------------------------
   GSP side
   ------------------------------------------------------------------------ */

/* The TMS34010 drives logical address bits 4-29 on its pins, bits 27-29
   only during the column address (UG p. 6-18 / PDF 111, Fig. 6-3), so the
   board sees bits 4-26 at most. The VRAM answers at 00000000h-007FFFFFh.

   On the plain GB1024 the VRAM answers again at 07800000h-07FFFFFFh: the
   Hercules software tests that copy as "shadow" program memory, and its
   vectors and pointer at FFFFxxxxh land there. Nothing answers at
   07000000h-077FFFFFh; the software probes it and must see no memory.

   The memory option (OM p. 18) replaces the board's memory mapper chips
   and adds two 1M x 8 SIMMs, 2 MB of plain DRAM. The Hercules software
   tests it as one block at 07000000h-07FFFFFFh. The VRAM copy is gone, so
   the vectors and pointer land at the top of the DRAM. The SIMMs have no
   serial port (THM p. 8-53 / PDF 596, pin names), so the screen refresh
   can only read VRAM.

   Returns 1 with the VRAM byte offset when the address is VRAM. */
static int
gb1024_vram_offset(const gb1024_t *gb, uint32_t bitaddr, uint32_t *off)
{
    uint32_t a = bitaddr & 0x07fffff0;

    if (a < 0x00800000) {
        *off = a >> 3;
        return 1;
    }
    if (!gb->dram && (a >= 0x07800000)) {
        *off = (a - 0x07800000) >> 3;
        return 1;
    }
    return 0;
}

/* Returns 1 with the DRAM byte offset when the memory option is fitted
   and the address is in it. */
static int
gb1024_dram_offset(const gb1024_t *gb, uint32_t bitaddr, uint32_t *off)
{
    uint32_t a = bitaddr & 0x07fffff0;

    if (gb->dram && (a >= 0x07000000)) {
        *off = (a - 0x07000000) >> 3;
        return 1;
    }
    return 0;
}

/* The Hercules software reaches the Bt473 at 06000000h-06000030h, which
   puts GSP A4 on RS0 and A5 on RS1. The table turns that RS1-RS0 value into
   the VGA port the RAMDAC code expects (BT Table 1, p. 4-46 / PDF 2). */
static const uint16_t gb1024_dac_port[4] = { 0x03c8, 0x03c9, 0x03c6, 0x03c7 };

static void gb1024_set_clock(gb1024_t *gb, uint8_t val);
static void gb1024_set_pixel_size(gb1024_t *gb, uint8_t val);

static uint16_t
gb1024_gsp_read(void *priv, uint32_t word_addr)
{
    gb1024_t *gb = (gb1024_t *) priv;
    uint32_t  a  = (word_addr << 4) & 0x07fffff0;
    uint32_t  off;

    if (gb1024_dram_offset(gb, a, &off))
        return gb->dram[off] | (gb->dram[off + 1] << 8);
    if (gb1024_vram_offset(gb, a, &off))
        return gb->vram[off] | (gb->vram[off + 1] << 8);

    /* Registers narrower than 16 bits leave the undriven data lines high. */
    switch (a) {
        case 0x06000000:
        case 0x06000010:
        case 0x06000020:
        case 0x06000030:
            return 0xff00 | bt473_ramdac_in(gb1024_dac_port[(a >> 4) & 3], gb->clk_latch & 0x08,
                                            gb->ramdac, &gb->vga.svga);
        case 0x060001c0:
            return 0xfff0 | gb->clk_latch;
        case 0x060001e0:
            return 0xffe0 | gb->pix_latch;

        default:
            break;
    }

    gb1024_log("GB1024: GSP read of undriven %08X\n", a);
    return 0xffff;
}

static void
gb1024_gsp_write(void *priv, uint32_t word_addr, uint16_t data, uint16_t mask)
{
    gb1024_t *gb = (gb1024_t *) priv;
    uint32_t  a  = (word_addr << 4) & 0x07fffff0;
    uint32_t  off;

    if (gb1024_dram_offset(gb, a, &off)) {
        if (mask & 0x00ff)
            gb->dram[off] = data & 0xff;
        if (mask & 0xff00)
            gb->dram[off + 1] = data >> 8;
        return;
    }
    if (gb1024_vram_offset(gb, a, &off)) {
        if (mask & 0x00ff)
            gb->vram[off] = data & 0xff;
        if (mask & 0xff00)
            gb->vram[off + 1] = data >> 8;
        return;
    }

    if (!(mask & 0x00ff)) {
        gb1024_log("GB1024: GSP high-byte write %04X to %08X dropped\n", data, a);
        return;
    }

    switch (a) {
        case 0x06000000:
        case 0x06000010:
        case 0x06000020:
        case 0x06000030:
            bt473_ramdac_out(gb1024_dac_port[(a >> 4) & 3], gb->clk_latch & 0x08, data & 0xff,
                             gb->ramdac, &gb->vga.svga);
            break;
        case 0x060000c0:
            gb1024_set_clock(gb, data & 0x0f);
            break;
        case 0x060000e0:
            gb1024_set_pixel_size(gb, data & 0x1f);
            break;

        default:
            gb1024_log("GB1024: GSP write %04X to undriven %08X dropped\n", data, a);
            break;
    }
}

static void
gb1024_gsp_int_out(UNUSED(void *priv), int state)
{
    /* No Hercules program uses a hardware interrupt from the card, and the
       HINT wiring is unknown: the line is not connected. */
    gb1024_log("GB1024: GSP INTOUT = %i\n", state);
}

/* ------------------------------------------------------------------------
   Display
   ------------------------------------------------------------------------ */

static void
gb1024_recalc_period(gb1024_t *gb)
{
    if (gb->vclk)
        gb->vclk_period = (uint64_t) ((cpuclock / (double) gb->vclk) * (double) (1ULL << 32));
    else
        gb->vclk_period = 0;
}

/* The 82706 dot clock: OS3 (25.17 MHz) or OS2 (28.3 MHz) as Miscellaneous
   Output bits 3-2 select. The other codes select EXTCLK, which is not known
   to be wired on this board, or are reserved (I706 p. 4-621 / PDF 4,
   pins 50-52). */
static uint32_t
gb1024_vga_dot_clock(const gb1024_t *gb)
{
    switch (gb->vga.svga.miscout & 0x0c) {
        case 0x00:
            return 25175000;
        case 0x04:
            return 28322000;
        default:
            return 0;
    }
}

/* VCLK is derived from the dot clock of the video system (UG p. 9-3 /
   PDF 194). The Hercules software uses code 2 to hand the dot clock to the
   82706, and one mux is modeled as feeding both the Bt473 and the VCLK
   divider, so in code 2 the GSP keeps its video timing at the 82706's dot
   clock / 8. Code 0 drives no clock, so VCLK stops and the GSP's video
   timing with it. */
static void
gb1024_update_vclk(gb1024_t *gb)
{
    if ((gb->clk_latch & 0x07) == 2)
        gb->vclk = gb1024_vga_dot_clock(gb) / 8;
    else
        gb->vclk = gb1024_dot_clock[gb->clk_latch & 0x07] / 8;
    tms34010_set_vclk(gb->gsp, gb->vclk);
    gb1024_recalc_period(gb);

    if (!gb->vclk) {
        gb1024_log("GB1024: clock code %i, VCLK stopped\n", gb->clk_latch & 0x07);
        timer_disable(&gb->line_timer);
    } else if (!timer_is_enabled(&gb->line_timer))
        timer_set_delay_u64(&gb->line_timer, 2 * TIMER_USEC);
}

/* Clock select latch: bits 2-0 pick the dot clock, bit 3 is the Bt473's
   RS2. */
static void
gb1024_set_clock(gb1024_t *gb, uint8_t val)
{
    gb->clk_latch = val;
    gb1024_update_vclk(gb);
}

/* Pixel size latch. Bits 1-0 give the GSP pixel depth the board fetches
   (3 = 8, 2 = 16, 1 = 32 bits); 0 hands the monitor to the 82706. Bits 4-2
   are kept as written. */
static void
gb1024_set_pixel_size(gb1024_t *gb, uint8_t val)
{
    int tiga = !!(val & 0x03);

    gb->pix_latch = val;
    if (tiga != gb->tiga_source) {
        gb->tiga_source = tiga;
        gb->first_line  = 1;
        gb->in_vblank   = 1;
        svga_set_override(&gb->vga.svga, tiga);
        gb1024_update_decode(gb);
        /* The 82706 picture leaves the screen with the switch. A GSP that
           still has its reset timing (all I/O registers 0, UG p. 6-3 /
           PDF 96) times no frame and never replaces it, so blank it here;
           a timed frame overwrites it at the next vertical blank. */
        monitor_t *monitor = gb->vga.svga.monitor;
        bitmap_t  *target  = monitor->target_buffer;
        if (tiga && target && (monitor->mon_xsize > 0) && (monitor->mon_ysize > 0)) {
            video_wait_for_buffer_monitor(monitor);
            for (int y = 0; (y < monitor->mon_ysize) && (y < target->h); y++)
                memset(target->line[y], 0, MIN(monitor->mon_xsize, target->w) * sizeof(uint32_t));
            video_blit_memtoscreen_monitor(0, 0, monitor->mon_xsize, monitor->mon_ysize, monitor);
        }
        gb1024_log("GB1024: display source %s\n", tiga ? "GSP" : "VGA");
    }
}

/* One pixel through the Bt473 with OL3-OL0 at 0, from what the board puts
   on its R7-R0, G7-G0 and B7-B0 inputs. S1-S0 come from CR3-CR2, which
   selects among the modes of BT Table 3, p. 4-48 / PDF 4. 8-bit true
   color is rrrgggbb and 15-bit is 0rrrrrgg gggbbbbb on R and G, each with
   the low DAC bits zero (BT p. 4-49 / PDF 5). The overlay is handled by
   the caller. */
static uint32_t
gb1024_dac_pixel(const svga_t *svga, uint8_t cmd, uint8_t r, uint8_t g, uint8_t b)
{
    int     sel = (cmd >> 6) & 3;
    uint8_t p;
    uint8_t pr;
    uint8_t pg;
    uint8_t pb;

    if (sel == 3) {
        if (((cmd >> 2) & 3) != 3)
            return 0;
        return makecol32((r << 1) & 0xf8, ((r << 6) | (g >> 2)) & 0xf8, (g << 3) & 0xf8);
    }

    switch ((cmd >> 2) & 3) {
        case 0:
            pr = svga->vgapal[r & svga->dac_mask].r;
            pg = svga->vgapal[g & svga->dac_mask].g;
            pb = svga->vgapal[b & svga->dac_mask].b;
            return makecol32(pr, pg, pb);
        case 1:
            return makecol32(r, g, b);
        case 2:
            p = (sel == 0) ? r : ((sel == 1) ? g : b);
            return svga->pallook[p & svga->dac_mask];
        default:
            p = (sel == 0) ? r : ((sel == 1) ? g : b);
            return makecol32(p & 0xe0, (p << 3) & 0xe0, (p << 6) & 0xc0);
    }
}

static void
gb1024_blit(monitor_t *monitor, int w, int h, int bpp)
{
    if ((w <= 0) || (h <= 0))
        return;

    if ((w != monitor->mon_xsize) || (h != monitor->mon_ysize) || video_force_resize_get_monitor(monitor)) {
        monitor->mon_xsize = w;
        monitor->mon_ysize = h;
        set_screen_size_monitor(w, h, monitor);

        if (video_force_resize_get_monitor(monitor))
            video_force_resize_set_monitor(0, monitor);
    }
    video_blit_memtoscreen_monitor(0, 0, monitor->mon_xsize, monitor->mon_ysize, monitor);
    frames++;

    monitor->mon_res_x = w;
    monitor->mon_res_y = h;
    monitor->mon_bpp   = bpp;
}

/* The refresh cycle of a line puts SRFADR (DPYADR bits 15-2) out as logical
   address bits 10-23, ORed with DPYTAP from bit 4 up (UG p. 6-17..6-18 /
   PDF 110-111, DPYTAP p. 6-25 / PDF 118). The core hands those over as the
   row address (logical bits 12-23) and the column address (LAD pins of the
   column phase, logical bit 4 up); column bits above LAD10 carry logical
   bits 27-29, which the board does not decode. The VRAM shift registers
   then clock the line out serially from that address. */
static void
gb1024_render_line(gb1024_t *gb, const tms34010_line_t *line)
{
    const svga_t   *svga    = &gb->vga.svga;
    monitor_t      *monitor = svga->monitor;
    bitmap_t       *target  = monitor->target_buffer;
    const uint16_t *io      = gb->gsp->ioregs;
    uint8_t         cmd     = bt473_ramdac_get_command(gb->ramdac);
    uint32_t        bitaddr;
    uint32_t        off  = 0;
    uint32_t       *p;
    int             driven;
    int             fetch;
    int             width;
    int             height;
    int             y;
    int             ol;
    int             ol_src;
    uint8_t         d[4];

    if (!target)
        return;

    switch (gb->pix_latch & 3) {
        case 1:
            fetch = 4;
            break;
        case 2:
            fetch = 2;
            break;
        default:
            fetch = 1;
            break;
    }

    width  = (line->hsblnk > line->heblnk) ? ((line->hsblnk - line->heblnk) * 8) : 0;
    height = (io[TMS34010_VSBLNK] > io[TMS34010_VEBLNK]) ? (io[TMS34010_VSBLNK] - io[TMS34010_VEBLNK]) : 0;
    if (fetch == 2)
        width >>= 1;
    if (line->interlaced)
        height <<= 1;
    if (width > target->w)
        width = target->w;
    if (height > target->h)
        height = target->h;

    if (line->vblank) {
        if (!gb->in_vblank && !gb->first_line)
            gb1024_blit(monitor, width, height, fetch * 8);
        gb->in_vblank  = 1;
        gb->first_line = 1;
        return;
    }
    gb->in_vblank = 0;

    if (gb->first_line) {
        video_wait_for_buffer_monitor(monitor);
        gb->first_line = 0;
    }

    /* In interlaced mode the odd field starts at DPYSTRT and holds the top
       line of the frame; before an even field the GSP steps the row
       address by half of DUDATE, so the even field holds the line below
       each odd one (UG p. 9-12 / PDF 203, p. 6-20 / PDF 113). */
    y = line->vcount - io[TMS34010_VEBLNK];
    if (line->interlaced)
        y = (y << 1) + !line->field;
    if ((y < 0) || (y >= height))
        return;
    p = target->line[y];

    if (!line->enabled) {
        memset(p, 0, width * sizeof(uint32_t));
        return;
    }

    /* The Bt473 puts command bits CR3-CR0 out on pins (BT p. 4-53 /
       PDF 9), and the board uses CR1-CR0 to pick what drives OL3-OL0.
       11 is overlay off. 00 is 32 bpp pixel bits 31-28, which the
       Hercules TEST program's overlay screen settles. 10 is 16 bpp pixel
       bit 15; which OL input that bit reaches
       is modeled, not known: it is taken to ride the same serial data line
       as 32 bpp bit 31, which feeds OL3, so it selects overlay color 8.
       No Hercules software writes any other combination; it is modeled
       as overlay off. */
    ol_src = 0;
    if (((cmd & 0x03) == 0x00) && (fetch == 4))
        ol_src = 4;
    else if (((cmd & 0x03) == 0x02) && (fetch == 2))
        ol_src = 2;

    if (cmd != gb->logged_command) {
        gb->logged_command = cmd;
        gb1024_log("GB1024: Bt473 command %02X, pixel size %02X\n", cmd, gb->pix_latch);
        if (((cmd & 0x03) != 0x03) && !ol_src)
            gb1024_log("GB1024: overlay select %i with %i-bit pixels not modeled, overlay off\n", cmd & 0x03, fetch * 8);
    }

    bitaddr = ((uint32_t) line->rowaddr << 12) | (((uint32_t) line->coladdr << 4) & 0x7ff0);
    driven  = gb1024_vram_offset(gb, bitaddr, &off);

    for (int x = 0; x < width; x++) {
        for (int i = 0; i < fetch; i++) {
            d[i] = driven ? gb->vram[off & (GB1024_VRAM_SIZE - 1)] : 0xff;
            off++;
        }
        /* A nonzero OL3-OL0 selects an overlay color whatever the color
           mode (BT p. 4-49 / PDF 5). */
        if (ol_src == 4)
            ol = d[3] >> 4;
        else if (ol_src == 2)
            ol = (d[1] & 0x80) ? 0x08 : 0x00;
        else
            ol = 0;
        if (ol) {
            p[x] = bt473_ramdac_get_overlay(gb->ramdac, ol);
            continue;
        }
        switch (fetch) {
            case 1:
                p[x] = gb1024_dac_pixel(svga, cmd, 0, d[0], 0);
                break;
            case 2:
                /* The high byte of the word drives R7-R0. */
                p[x] = gb1024_dac_pixel(svga, cmd, d[1], d[0], 0);
                break;
            default:
                /* The low word drives R7-R0 and G7-G0 as in 16 bpp, the
                   next byte drives B7-B0. Modeled on the color table of
                   the Hercules TEST program, where byte 3 is never part
                   of a color. */
                p[x] = gb1024_dac_pixel(svga, cmd, d[1], d[0], d[2]);
                break;
        }
    }
}

/* One scan line per call from the VCLK-timed timer. A line shorter than
   2 us (a GSP left with reset timing has HTOTAL = 0) is run together with
   the following ones, so a single callback covers at least that long. */
static void
gb1024_line_poll(void *priv)
{
    gb1024_t       *gb = (gb1024_t *) priv;
    tms34010_line_t line;
    uint64_t        period = 0;
    uint64_t        floor  = 2 * TIMER_USEC;

    if (!gb->vclk_period)
        return;

    do {
        tms34010_video_line(gb->gsp, &line);
        if (gb->tiga_source)
            gb1024_render_line(gb, &line);
        period += (uint64_t) (line.vclks ? line.vclks : 1) * gb->vclk_period;
        /* GSP code run by the line may write a clock code that stops VCLK;
           gb1024_set_clock has then disabled the timer. */
        if (!gb->vclk_period)
            return;
    } while (period < floor);

    timer_advance_u64(&gb->line_timer, period);
}

/* ------------------------------------------------------------------------
   Device
   ------------------------------------------------------------------------ */

static void *
gb1024_init(const device_t *info)
{
    gb1024_t *gb = (gb1024_t *) calloc(1, sizeof(gb1024_t));
    svga_t   *svga;
    int       isa16 = !!(machines[machine].bus_flags & MACHINE_BUS_ISA16);

    /* The BIOS answers at C0000h-C6FFFh (OM p. 24). The image is 24 KB; the
       EPROM reads 00h above it. */
    rom_init(&gb->bios_rom, GB1024_ROM, 0xc0000, 0x7000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
    if (gb->bios_rom.rom != NULL)
        memset(gb->bios_rom.rom + 0x6000, 0x00, 0x1000);

    video_inform_card(&gb->vga.svga.timing, &timing_vga, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    /* The 82706 is an IBM VGA with no extended registers (I706 p. 4-625..
       4-626 / PDF 8-9). Its memory is one quarter of the board VRAM; the
       4 KB svga reads past its last byte fall in the next quarter or in
       the slack at the end of the board array. */
    vga_init(info, &gb->vga, 0);
    svga = &gb->vga.svga;
    /* The board owns the 3A0h-3DFh handler set and gates it with VGAEN, so
       svga must not add its own 3A0h-3BFh handlers on Misc Output writes. */
    svga->priv_parent = gb;

    gb->vram = calloc(GB1024_VRAM_SIZE + 4096, 1);
    free(svga->vram);
    if (device_get_config_int("memory")) {
        gb->dram   = calloc(GB1024_DRAM_SIZE, 1);
        svga->vram = gb->vram + GB1024_VGA_BASE_DRAM;
    } else
        svga->vram = gb->vram + GB1024_VGA_BASE;

    gb->ramdac   = device_add(&bt473_ramdac_device);
    svga->ramdac = gb->ramdac;
    /* The Bt473 stores its palette as 8 bits in both MPU modes and does
       the 6-bit conversion itself (BT p. 4-47 / PDF 3). */
    svga_set_ramdac_type(svga, RAMDAC_8BIT);

    /* HCS is tied so the GSP comes out of reset halted, waiting for the
       host (UG p. 6-35 / PDF 128). */
    gb->gsp          = (tms34010_t *) calloc(1, sizeof(tms34010_t));
    gb->gsp->priv    = gb;
    gb->gsp->read16  = gb1024_gsp_read;
    gb->gsp->write16 = gb1024_gsp_write;
    gb->gsp->int_out = gb1024_gsp_int_out;
    tms34010_set_vram(gb->gsp, gb->vram, 0x00000000, GB1024_VRAM_SIZE);
    tms34010_init(gb->gsp, GB1024_GSP_CLOCK, 1);

    mem_mapping_add(&gb->slow_mapping, 0xc7000, 0x1000,
                    gb1024_slow_readb, isa16 ? gb1024_slow_readw : NULL, NULL,
                    gb1024_slow_writeb, isa16 ? gb1024_slow_writew : NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, gb);
    mem_mapping_add(&gb->fast_mapping, 0xa0000, 0x10000,
                    gb1024_fast_readb, isa16 ? gb1024_fast_readw : NULL, NULL,
                    gb1024_fast_writeb, isa16 ? gb1024_fast_writew : NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, gb);

    io_sethandler(0x46e8, 0x0001, NULL, NULL, NULL, gb1024_46e8_out, NULL, NULL, gb);
    io_sethandler(0x0102, 0x0001, NULL, NULL, NULL, gb1024_pos_out, NULL, NULL, gb);

    timer_add(&gb->line_timer, gb1024_line_poll, gb, 0);

    gb->first_line = 1;
    gb->in_vblank  = 1;
    gb1024_update_decode(gb);

    return gb;
}

static int
gb1024_available(void)
{
    return rom_present(GB1024_ROM);
}

static void
gb1024_close(void *priv)
{
    gb1024_t *gb = (gb1024_t *) priv;

    tms34010_close(gb->gsp);
    free(gb->gsp);
    /* svga_close frees svga.vram, which points into the board array. */
    gb->vga.svga.vram = NULL;
    svga_close(&gb->vga.svga);
    free(gb->vram);
    free(gb->dram);
    free(gb);
}

static void
gb1024_speed_changed(void *priv)
{
    gb1024_t *gb = (gb1024_t *) priv;

    gb1024_recalc_period(gb);
    svga_recalctimings(&gb->vga.svga);
}

static void
gb1024_force_redraw(void *priv)
{
    gb1024_t *gb = (gb1024_t *) priv;

    gb->vga.svga.fullchange = gb->vga.svga.monitor->mon_changeframecount;
}

// clang-format off
static const device_config_t gb1024_config[] = {
    {
        .name           = "memory",
        .description    = "Memory option",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "None (GB1024)",        .value = 0 },
            { .description = "2 MB DRAM (GB1024+2)", .value = 2 },
            { .description = ""                                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t gb1024_device = {
    .name          = "Hercules Graphics Station GB1024",
    .internal_name = "hercules_gb1024",
    .flags         = DEVICE_ISA | DEVICE_ISA16,
    .local         = 0,
    .init          = gb1024_init,
    .close         = gb1024_close,
    .reset         = NULL,
    .available     = gb1024_available,
    .speed_changed = gb1024_speed_changed,
    .force_redraw  = gb1024_force_redraw,
    .config        = gb1024_config
};
