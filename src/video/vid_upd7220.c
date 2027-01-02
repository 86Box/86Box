/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NEC uPD7220, uPD7220A and uPD72020 graphics display controllers.
 *          Model differences follow the uPD7220 User's Manual, Appendix E.
 *
 * License: BSD-3-Clause
 * Copyright-holders: Angelo Salese, Miodrag Milanovic, Carl, Brian Johnson
 *                    (MAME developers)
 */
#include <86box/vid_upd7220.h>

#include <string.h>

#define FIFO_PARAMETER 0
#define FIFO_COMMAND   1
#define FIFO_READ      0
#define FIFO_WRITE     1

#define CMD_RESET      0x00
#define CMD_RESET2     0x01
#define CMD_RESET3     0x09
#define CMD_SYNC       0x0e
#define CMD_VSYNC      0x6e
#define CMD_CCHAR      0x4b
#define CMD_START      0x6b
#define CMD_BLANK      0x0c
#define CMD_BLANK2     0x05
#define CMD_ZOOM       0x46
#define CMD_CURS       0x49
#define CMD_PRAM       0x70
#define CMD_PITCH      0x47
#define CMD_WDAT       0x20
#define CMD_MASK       0x4a
#define CMD_FIGS       0x4c
#define CMD_FIGD       0x6c
#define CMD_GCHRD      0x68
#define CMD_RDAT       0xa0
#define CMD_CURD       0xe0
#define CMD_LPRD       0xc0
#define CMD_DMAR       0xa4
#define CMD_DMAW       0x24
#define CMD_WMASK      0x5a

#define WMASK_PN       0x80
#define WMASK_TM       0x40
#define WMASK_DTE      0x20
#define WMASK_CY       0x18

#define WORK_NONE      0
#define WORK_FIGD      1
#define WORK_GCHR      2
#define WORK_WDAT      3
#define WORK_RDAT      4
#define WORK_AREA      5

#define UCODE_ENTRY     0x40
#define UCODE_FRAME     0x60
#define UCODE_PARTITION 0x61

#define LPEN_WAIT_CLOCKS 5u

static void engine_schedule(upd7220_t *g);
static int  display_line(const upd7220_t *g, const uint8_t *ra, unsigned line,
                         upd7220_display_line_t *out);

static bool
microcoded(const upd7220_t *g)
{
    return g->control[UCODE_ENTRY] != 0;
}

static bool
is_reset(const upd7220_t *g, uint8_t cr)
{
    /* The RESET input decoder precedes the FIFO. DB0 is a don't-care
     * on the 7220, as is DB3 on the 7220A. */
    if (microcoded(g))
        return !(cr & (g->model == upd7220 ? 0xfe : 0xf6));
    return cr == CMD_RESET || (g->model != upd7220 && (cr == CMD_RESET2 || cr == CMD_RESET3));
}

/* PN repurposes DRQ and DACK as the top two address bits. The EC 1834
 * COL uses the full transfer address in character mode on the 7220. */
static uint32_t
address_mask(const upd7220_t *g)
{
    if (g->model == upd7220)
        return 0x3ffffu;

    const bool extended = (g->wmask_control & WMASK_PN) != 0;
    switch (g->mode & 0x22) {
        case 0x20: return extended ? 0x07fffu : 0x01fffu;
        case 0x00: return extended ? 0x3ffffu : 0x0ffffu;
        default:   return extended ? 0xfffffu : 0x3ffffu;
    }
}

/* The V200 graphics GDC keeps all 16 low cursor bits even in character
 * mode. The display and light pen still have their own address widths. */
static uint32_t
execution_mask(const upd7220_t *g)
{
    uint32_t mask = address_mask(g);
    return g->model == upd72020 ? mask | 0xffffu : mask;
}

/* Keep CURD's extra bits separate from the address used for VRAM. In
 * particular, enabling PN must not turn a previously latched WG into A19. */
static void
mask_addresses(upd7220_t *g)
{
    const uint32_t mask = execution_mask(g);
    if (g->model == upd72020)
        g->curs_high = (uint8_t) ((g->curs_high | (g->ead >> 16)) & ~(mask >> 16));
    g->ead &= mask;
    g->lad &= address_mask(g);
}

static uint16_t
dummy_read(void *opaque, uint32_t addr)
{
    (void) opaque;
    (void) addr;
    return 0xffff;
}

static void
dummy_write(void *opaque, uint32_t addr, uint16_t value)
{
    (void) opaque;
    (void) addr;
    (void) value;
}

static uint16_t
rotr16(uint16_t v)
{
    return (uint16_t) ((v >> 1) | (v << 15));
}

static uint16_t
rotl16(uint16_t v)
{
    return (uint16_t) ((v << 1) | (v >> 15));
}

static void
fifo_status(upd7220_t *g)
{
    if (g->fifo_count == 0)
        g->sr |= UPD7220_SR_EMPTY;
    else
        g->sr &= (uint8_t) ~UPD7220_SR_EMPTY;

    if (g->fifo_count == 16)
        g->sr |= UPD7220_SR_FULL;
    else
        g->sr &= (uint8_t) ~UPD7220_SR_FULL;

    if (g->read_ready)
        g->sr |= UPD7220_SR_DRDY;
    else
        g->sr &= (uint8_t) ~UPD7220_SR_DRDY;
}

static void
fifo_clear(upd7220_t *g)
{
    g->fifo_head = g->fifo_tail = g->fifo_count = 0;
    g->read_ready = g->read_clocks = 0;
    memset(g->fifo, 0, sizeof(g->fifo));
    memset(g->fifo_flag, -1, sizeof(g->fifo_flag));
    fifo_status(g);
}

static void
fifo_direction(upd7220_t *g, unsigned dir)
{
    if (g->fifo_dir != dir) {
        fifo_clear(g);
        g->fifo_dir = (uint8_t) dir;
        fifo_status(g);
    }
}

static void
schedule_read_latch(upd7220_t *g)
{
    /* The host reads a separate data register. Each byte takes four clocks
     * to move out of the RAM FIFO into that register (NEC manual 5-1). */
    /* CURD and LPRD turn the FIFO over to the host as a complete reply.
     * RDAT streams each memory cycle as soon as DBIN is available. */
    if (g->seq.roa && !g->seq.reading && g->fifo_count < 16)
        return;
    if (g->fifo_dir == FIFO_READ && g->fifo_count && !g->read_ready && !g->read_clocks)
        g->read_clocks = 4;
}

static bool
fifo_push(upd7220_t *g, uint8_t value, int flag)
{
    if (g->fifo_count == 16) {
        /* The chip loses the oldest byte on overflow (NEC manual 5-1).
         * Software must observe FULL; overflow never executes a byte early. */
        g->fifo_head = (uint8_t) ((g->fifo_head + 1) & 15);
        g->fifo_count--;
    }
    g->fifo[g->fifo_tail]      = value;
    g->fifo_flag[g->fifo_tail] = (int8_t) flag;
    g->fifo_tail               = (uint8_t) ((g->fifo_tail + 1) & 15);
    g->fifo_count++;
    fifo_status(g);
    schedule_read_latch(g);
    return true;
}

static bool
fifo_pop(upd7220_t *g, uint8_t *value, int *flag)
{
    if (!g->fifo_count) {
        *value = 0xff;
        *flag  = -1;
        fifo_status(g);
        return false;
    }
    *value       = g->fifo[g->fifo_head];
    *flag        = g->fifo_flag[g->fifo_head];
    g->fifo_head = (uint8_t) ((g->fifo_head + 1) & 15);
    g->fifo_count--;
    fifo_status(g);
    return true;
}

/* Command processing times from the NEC user's manual, in 2xWCLK periods.
 * Data-transfer commands add memory-cycle work separately. */
static uint8_t
command_cost(uint8_t cr)
{
    if (cr == CMD_RESET || cr == CMD_RESET2 || cr == CMD_RESET3)
        return 6;
    if ((cr & 0xfe) == CMD_SYNC)
        return 6;
    if ((cr & 0xfe) == CMD_VSYNC)
        return 12;
    if (cr == CMD_CCHAR)
        return 10;
    if (cr == CMD_START)
        return 12;
    if ((cr & 0xfe) == CMD_BLANK || cr == CMD_BLANK2)
        return 6;
    if (cr == CMD_ZOOM)
        return 10;
    if (cr == CMD_CURS)
        return 6;
    if ((cr & 0xf0) == CMD_PRAM)
        return 10;
    if (cr == CMD_PITCH)
        return 10;
    if ((cr & 0xe4) == CMD_WDAT)
        return ((cr >> 3) & 3) == 2 ? 14 : 12;
    if (cr == CMD_MASK)
        return 10;
    if (cr == CMD_FIGS)
        return 10;
    if (cr == CMD_FIGD)
        return 18;
    if (cr == CMD_GCHRD)
        return 16;
    if ((cr & 0xe4) == CMD_RDAT)
        return ((cr >> 3) & 3) == 3 ? 12 : 14;
    if (cr == CMD_CURD)
        return 14;
    if (cr == CMD_LPRD)
        return 12;
    if ((cr & 0xe4) == CMD_DMAR)
        return 14;
    if ((cr & 0xe4) == CMD_DMAW)
        return 12;
    return 6;
}

static uint8_t
parameter_cost(const upd7220_t *g)
{
    if ((g->cr & 0xf0) == CMD_PRAM)
        return 4;
    if ((g->cr & 0xe4) == CMD_WDAT)
        return (g->cr & 0x10) ? 8 : (g->param_ptr ? 4 : 2);
    /* Approximate the 7220's 4..64 clocks as one shift per dot position.
     * The later parts do not need the additional shifts. */
    if (g->cr == CMD_CURS && g->param_ptr == 2)
        return g->model == upd7220 ? 4 * (1 + (g->pending_byte >> 4)) : 4;
    return 2;
}

static void
figs_defaults(upd7220_t *g)
{
    /* DIR is not reset by the FIGS post-operation reset; software can rely on
     * the current drawing direction surviving WDAT/FIGD. */
    g->figs.type = 0;
    g->figs.gd   = 0;
    g->figs.dc   = 0;
    g->figs.d    = 8;
    g->figs.d1   = 0x3fff;
    g->figs.d2   = 8;
    g->figs.dm   = 0x3fff;
}

static void
load_line_pattern(upd7220_t *g)
{
    g->pattern = (uint16_t) (g->ra[8] | ((uint16_t) g->ra[9] << 8));
}

static void
reset_figs(upd7220_t *g)
{
    figs_defaults(g);
    if (g->model == upd72020)
        load_line_pattern(g);
}

/* A programmed zero selects the full range of a vertical counter. */
static uint16_t
vertical_count(uint16_t value, uint16_t limit)
{
    return value ? value : limit;
}

/* PH, DS, VH and VL were added on the 7220A (Appendix E). VS and AL
 * straddle two parameters. Preserve the other half on a short command. */
static void
timing_byte(upd7220_t *g, unsigned p, uint8_t data)
{
    switch (p) {
        case 1:
            g->mode = data;
            mask_addresses(g);
            break;
        case 2:
            g->aw = (data & 0xfe) + 2;
            /* SYNC/RESET P2 and PITCH share the low-byte load on the 7220/A
             * (control ROM 18h and 0Fh). Only the display width is biased.
             * V200: 25h/26h/27h give three distinct RDAT strides. */
            g->pitch = (g->pitch & 0x100) | data;
            break;
        case 3:
            g->hs = (data & 0x1f) + 1;
            g->vs = vertical_count((g->vs & 0x18) | (data >> 5), 32);
            break;
        case 4:
            g->vs  = vertical_count(((data & 3) << 3) | (g->vs & 7), 32);
            g->hfp = (data >> 2) + 1;
            break;
        case 5:
            g->hbp = (data & 0x3f) + 1;
            if (g->model != upd7220) {
                g->pitch = (g->pitch & 0xff) | ((data & 0x40) << 2);
                g->draw_wait_enabled = data >> 7;
            }
            break;
        case 6:
            g->vfp = vertical_count(data & 0x3f, 64);
            if (g->model != upd7220) {
                g->vh = data >> 7;
                g->vl = (data >> 6) & 1;
            }
            break;
        case 7:
            g->al = vertical_count((g->al & 0x300) | data, 1024);
            break;
        case 8:
            g->al  = vertical_count(((data & 3) << 8) | (g->al & 0xff), 1024);
            g->vbp = vertical_count(data >> 2, 64);
            break;
    }
}

static uint16_t
transfer_mask(unsigned type, uint16_t mask)
{
    switch (type & 3) {
        case 2:
            return (uint16_t) (mask & 0x00ff);
        case 3:
            return (uint16_t) (mask & 0xff00);
        default:
            return mask;
    }
}

static void
write_vram_op(upd7220_t *g, unsigned type, unsigned mod,
              uint16_t data, uint16_t mask)
{
    uint16_t cur = g->vram_read(g->opaque, g->ead);
    uint16_t m   = transfer_mask(type, mask & g->wmask);
    uint16_t d   = (uint16_t) (data & m);

    switch (mod & 3) {
        case 0:
            cur = (uint16_t) ((cur & ~m) | d);
            break; /* replace */
        case 1:
            cur = (uint16_t) (cur ^ d);
            break; /* complement */
        case 2:
            cur = (uint16_t) (cur & ~d);
            break; /* reset */
        case 3:
            cur = (uint16_t) (cur | d);
            break; /* set */
    }
    g->vram_write(g->opaque, g->ead, cur);
}

static uint16_t
read_vram_type(upd7220_t *g, unsigned type)
{
    uint16_t v = g->vram_read(g->opaque, g->ead);
    if ((type & 3) == 2)
        return (uint16_t) (v & 0x00ff);
    if ((type & 3) == 3)
        return (uint16_t) ((v >> 8) & 0x00ff);
    return v;
}

static uint16_t
effective_pitch(const upd7220_t *g, bool drawing)
{
    bool mixed = ((g->mode & 0x22) == 0x00);
    bool graph = drawing && ((g->mode & 0x22) == 0x02);
    return (mixed || graph) ? (uint16_t) (g->pitch >> g->figs.gd) : g->pitch;
}

static int32_t
sext14(uint16_t v)
{
    v &= 0x3fff;
    return (v & 0x2000) ? (int32_t) (v | 0xffffc000u) : (int32_t) v;
}

/* Address step for a full-word transfer. */
static void
next_word(upd7220_t *g, unsigned direction, uint16_t pitch)
{
    static const int8_t xdir[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
    static const int8_t ydir[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
    int32_t             a       = (int32_t) g->ead + xdir[direction & 7] + ydir[direction & 7] * (int32_t) pitch;
    g->ead                      = (uint32_t) a & execution_mask(g);
}

static bool
bitmap_drawing(const upd7220_t *g)
{
    return (g->mode & 0x22) == 0x02 || ((g->mode & 0x22) == 0 && g->figs.gd);
}

static uint16_t
pattern_at(const upd7220_t *g, unsigned cycle)
{
    if (bitmap_drawing(g))
        return ((g->pattern >> (cycle & 15)) & 1) ? 0xffff : 0x0000;
    return g->pattern;
}

static void
step_dot(upd7220_t *g, unsigned direction, uint16_t p)
{
    switch (direction & 7) {
        case 0:
            g->ead += p;
            break;
        case 1:
            g->ead += p;
            if (g->mask & 0x8000)
                g->ead++;
            g->mask = rotl16(g->mask);
            break;
        case 2:
            if (g->mask & 0x8000)
                g->ead++;
            g->mask = rotl16(g->mask);
            break;
        case 3:
            g->ead -= p;
            if (g->mask & 0x8000)
                g->ead++;
            g->mask = rotl16(g->mask);
            break;
        case 4:
            g->ead -= p;
            break;
        case 5:
            g->ead -= p;
            if (g->mask & 0x0001)
                g->ead--;
            g->mask = rotr16(g->mask);
            break;
        case 6:
            if (g->mask & 0x0001)
                g->ead--;
            g->mask = rotr16(g->mask);
            break;
        case 7:
            g->ead += p;
            if (g->mask & 0x0001)
                g->ead--;
            g->mask = rotr16(g->mask);
            break;
    }
    g->ead &= execution_mask(g);
}

static void
next_pixel(upd7220_t *g, unsigned direction)
{
    /* GD also selects the graphics drawing pitch in bitmap display mode. */
    step_dot(g, direction, effective_pitch(g, true));
}

/* After a word or byte of WDAT or RDAT. In graphics mode the mask turns by a
 * dot, and the address moves only when the mask leaves the word, in both
 * directions (measured on an EC 1834 and on a PC-9821V200; the uPD7220A is
 * assumed to do the same).
 * PC-9821V200, RDAT98 1.8 pages 1 and B: on the 72020 both PIO
 * directions use the drawing pitch, even for a whole-word step. */
static void
step_pio(upd7220_t *g)
{
    const bool     enhanced = g->model == upd72020;
    const bool     dots     = enhanced ? bitmap_drawing(g) : (g->mode & 0x22) == 2;
    const uint16_t pitch    = effective_pitch(g, enhanced);

    if (dots && !g->wg)
        step_dot(g, g->figs.dir, pitch);
    else
        next_word(g, g->figs.dir, pitch);
}

static void
draw_dot(upd7220_t *g, unsigned cycle)
{
    write_vram_op(g, 0, g->bitmap_mod, pattern_at(g, cycle), g->mask);
}

/* NEC user's manual 2-15..2-18: four 2xWCLK periods per RMW cycle at
 * display zoom 1 or 2; larger zooms lengthen the memory cycle. */
static uint32_t
memory_cost(const upd7220_t *g)
{
    return g->disp > 1 ? 2u * ((uint32_t) g->disp + 1) : 4u;
}

static int
bus_timing_valid(const upd7220_t *g)
{
    return g->bus_timing_enabled && g->aw && g->hs && g->hfp && g->hbp && g->al && g->vs;
}

static uint32_t
bus_line_clocks(const upd7220_t *g)
{
    return ((uint32_t) g->aw + g->hfp + g->hs + g->hbp) * 2u;
}

static uint32_t
bus_frame_lines(const upd7220_t *g)
{
    /* VL=0 gives an odd number of lines over two interlaced fields. */
    return (uint32_t) g->vbp + g->al + g->vfp + g->vs + ((g->mode & 8) && g->field && !g->vl);
}

static void
set_drq(upd7220_t *g, int level)
{
    if (g->dma_drq == !!level)
        return;
    g->dma_drq = (uint8_t) !!level;
    if (g->drq_changed)
        g->drq_changed(g->opaque, level);
}

static void
dma_request_update(upd7220_t *g)
{
    int request = !!(g->sr & UPD7220_SR_DMA) && g->dma_bytes_left;
    if (request && bus_timing_valid(g)) {
        /* Manual 5-3: DREQ is inhibited throughout horizontal blank and
         * VFP/VS. Flashless DMA is confined to the vertical back porch.
         * On the EC 1834 COL adapter it was measured to run in the front
         * porch and VSYNC lines as well. */
        const uint32_t active_end = (uint32_t) g->vbp + g->al;
        const int      in_porch   = g->bus_line < g->vbp;
        const int      in_active  = !in_porch && g->bus_line < active_end;
        request = g->bus_hclock < 2u * g->aw &&
                  (in_porch || (in_active ? (!(g->mode & 0x10u) || !g->de)
                                          : (g->options & UPD7220_OPT_DMA_ALL_VBLANK) != 0));
    }
    set_drq(g, request);
}

static uint32_t
dma_bus_event(const upd7220_t *g)
{
    if (!(g->sr & UPD7220_SR_DMA) || !bus_timing_valid(g))
        return 0;
    uint32_t h      = g->bus_hclock % bus_line_clocks(g);
    uint32_t aw_end = 2u * g->aw;
    return h < aw_end ? aw_end - h : bus_line_clocks(g) - h;
}

/* uPD72020 dual-port VRAM. Each DT loads the serial port at the start
 * of a line or when DAD[7:0] rolls over. Count repeated addresses once.
 * Modes 1 and 2 add periodic transfers, even in blanking. */
static bool
dt_cycle(const upd7220_t *g, uint32_t word, uint32_t line)
{
    const unsigned cy = (g->wmask_control & WMASK_CY) >> 3;
    if (cy >= 2 && !(g->mode & 4) && !(word % (1u << cy)))
        return true;
    if (!g->de || word >= g->aw || line < g->vbp || line >= (uint32_t) g->vbp + g->al)
        return false;
    if (!word)
        return true;

    upd7220_display_line_t row;
    if (!display_line(g, g->ra, line - g->vbp, &row))
        return false;
    const unsigned hold   = !row.character && (g->ra[row.area * 4 + 3] & 0x40);
    const unsigned repeat = ((unsigned) g->disp + 1u) << hold;
    return !(word % repeat) && !((row.addr + (word / repeat) * row.step) & 0xff);
}

/* AW -> HFP -> HS -> HBP. REFRESH wins even with DE clear. In flashless
 * mode the active raster owns the bus; command decoding can still run.
 * See NEC user's manual 2-4, 4-21 and 6-3. */
static uint32_t
bus_window(const upd7220_t *g, uint32_t h, uint32_t line,
           int *available)
{
    const uint32_t word     = 2u;
    uint32_t       aw       = g->aw * word;
    uint32_t       hs_start = aw + g->hfp * word;
    uint32_t       hs_end   = hs_start + g->hs * word;
    uint32_t       end;
    int            refresh = h >= hs_start && h < hs_end && (g->mode & 0x04u);
    int            active  = h < aw && line >= g->vbp && line < (uint32_t) g->vbp + g->al;
    if (g->wmask_control & WMASK_DTE) {
        /* One dummy cycle follows the last DT in a consecutive run. */
        uint32_t pos       = h / word;
        uint32_t prev      = pos ? pos - 1 : bus_line_clocks(g) / word - 1;
        uint32_t prev_line = pos ? line : (line ? line - 1 : bus_frame_lines(g) - 1);
        *available = !refresh && !dt_cycle(g, pos, line) && !dt_cycle(g, prev, prev_line);
        return word - h % word;
    }
    *available = !refresh && !(active && g->de && (g->mode & 0x10u));
    if (h < aw)
        end = aw;
    else if (h < hs_start)
        end = hs_start;
    else if (h < hs_end)
        end = hs_end;
    else
        end = bus_line_clocks(g);
    return end - h;
}

static void
bus_advance(upd7220_t *g, uint32_t clocks)
{
    if (!bus_timing_valid(g))
        return;
    uint32_t width = bus_line_clocks(g);
    uint64_t h     = (uint64_t) g->bus_hclock + clocks;
    g->bus_line    = (uint16_t) (((uint64_t) g->bus_line + h / width) % bus_frame_lines(g));
    g->bus_hclock  = (uint32_t) (h % width);
}

/* Reserve a whole RMW operation on a display-word boundary. Never start a
 * cycle that would run into a refresh or protected display slot. Adjacent
 * available intervals are joined, including across a vertical-blank line.
 * All arithmetic is in integer clock edges, not elapsed microseconds. */
static uint32_t
memory_wait_for(const upd7220_t *g, uint32_t cost, int host)
{
    if (!bus_timing_valid(g))
        return 0;
    const uint32_t word    = 2u;
    uint32_t       width   = bus_line_clocks(g);
    uint32_t       height  = bus_frame_lines(g);
    uint32_t       h       = g->bus_hclock % width;
    uint32_t       line    = g->bus_line % height;
    uint32_t       elapsed = 0, start = 0, run = 0;
    /* DT can split every line into intervals shorter than a zoomed RMW.
     * Retry on the next line instead of scanning an entire frame. */
    uint32_t       limit = (g->wmask_control & WMASK_DTE) ? width + cost : width * height + cost;
    while (elapsed < limit) {
        int      available;
        uint32_t span = bus_window(g, h, line, &available);
        if (host) {
            uint32_t hs_start = 2u * (g->aw + g->hfp);
            uint32_t hs_end   = hs_start + 2u * g->hs;
            available         = !(h >= hs_start && h < hs_end && (g->mode & 4u));
        }
        if (!available)
            run = 0;
        else {
            if (!run) {
                uint32_t align = (word - h % word) % word;
                if (align < span) {
                    start = elapsed + align;
                    run   = span - align;
                }
            } else
                run += span;
            if (run >= cost)
                return start;
        }
        elapsed += span;
        h += span;
        if (h == width) {
            h    = 0;
            line = (line + 1u) % height;
        }
    }
    /* Too-small intervals have no complete grant. Reconsider at the next
     * boundary; the out-of-FIFO RESET decoder can always recover. */
    return width - g->bus_hclock % width;
}

static uint32_t
memory_wait(const upd7220_t *g)
{
    return memory_wait_for(g, memory_cost(g), 0);
}

uint32_t
upd7220_host_bus_begin(upd7220_t *g)
{
    g->host_bus_requested = 1;
    if (g->bus_waiting) {
        /* This is a future grant, not an RMW already owning the memory. */
        g->busy_clocks = 0;
        g->bus_waiting = 0;
    }
    return g->work_kind != WORK_NONE && !g->pending_valid && !g->row_waiting
        ? g->busy_clocks
        : 0;
}

uint32_t
upd7220_host_bus_wait(const upd7220_t *g, uint32_t clocks)
{
    return memory_wait_for(g, clocks, 1);
}

void
upd7220_host_bus_end(upd7220_t *g)
{
    g->host_bus_requested = 0;
    engine_schedule(g);
}

void
upd7220_enable_bus_timing(upd7220_t *g, int enabled)
{
    g->bus_timing_enabled = (uint8_t) !!enabled;
    if (g->bus_waiting) {
        g->bus_waiting = 0;
        g->busy_clocks = 0;
        engine_schedule(g);
    }
    dma_request_update(g);
}

void
upd7220_set_bus_position(upd7220_t *g, uint32_t hclock, uint16_t line)
{
    g->bus_hclock = bus_timing_valid(g) ? hclock % bus_line_clocks(g) : hclock;
    g->bus_line   = bus_timing_valid(g) ? line % bus_frame_lines(g) : line;
    if (g->bus_waiting) {
        g->bus_waiting = 0;
        g->busy_clocks = 0;
        engine_schedule(g);
    }
    dma_request_update(g);
}

static void
finish_work(upd7220_t *g)
{
    const bool    area = g->work_kind == WORK_GCHR || g->work_kind == WORK_AREA;
    const uint8_t type = g->figs.type;

    if (g->work_kind == WORK_GCHR && microcoded(g)) {
        g->seq.roa        = 0;
        g->command_active = 0;
    }
    g->work_kind = WORK_NONE;
    g->sr &= (uint8_t) ~UPD7220_SR_DRAW;
    reset_figs(g);
    if (area) {
        /* DIR has turned round after each row, the last one too. Seen on an
         * EC 1834 (uPD7220) and measured on a uPD72020, zoomed rows too. On
         * the EC 1834 the figure type survives as well: with FIGS left out,
         * each FIGD then draws eight dots, to alternating sides. The uPD72020
         * draws a single dot. The uPD7220A is assumed to be like the uPD7220. */
        if (g->model != upd72020)
            g->figs.type = type;
        g->figs.dir  = (uint8_t) ((g->work_dir + ((g->work_row & 1) ? 4 : 0)) & 7);
    }
}

/* Complete exactly one memory/DDA cycle. */
static void
figure_step(upd7220_t *g)
{
    uint32_t i = g->work_index;
    if (g->work_kind == WORK_WDAT) {
        /* The byte selection only positions the input data. "The unspecified
         * byte is treated as all zeros" (uPD7220 data sheet, WDAT), and the
         * entire execution mask still participates in the write (seen on a
         * PC-9821V200, and on an EC 1834 in all three modes). */
        write_vram_op(g, 0, g->bitmap_mod, g->work_data, g->mask);
        step_pio(g);
        if (++g->work_index > g->figs.dc)
            finish_work(g);
        return;
    }
    if (g->work_kind == WORK_GCHR || g->work_kind == WORK_AREA) {
        /* The pattern starts at RA15 and the drawing goes back and forth:
         * odd rows run the opposite way with the pattern read in reverse, so
         * every row starts in the same column. The step between rows is
         * DIR+2, or DIR+1 for slanted characters (FIGS SL). This matches
         * MAME's draw_char. NP2kai and DOSBox-X also draw RA15 first with
         * aligned rows, though they restart each row instead of reversing. */
        unsigned zoom  = (unsigned) g->gchr + 1;
        unsigned width = g->figs.d ? g->figs.d : 8;
        unsigned odd   = g->work_row & 1;
        unsigned bit   = i / zoom;
        /* FIGD keeps the line pattern, only GCHRD goes through RA15 to RA8. */
        if (g->work_kind == WORK_GCHR && !microcoded(g)) {
            uint8_t row = g->ra[15 - ((g->work_row / zoom) & 7)];
            g->pattern  = (uint16_t) (row | ((uint16_t) row << 8));
        }
        draw_dot(g, odd ? width - 1 - bit : bit);
        if (++g->work_index < width * zoom) {
            next_pixel(g, odd ? ((g->work_dir + 4) & 7) : g->work_dir);
        } else {
            next_pixel(g, (g->work_dir + ((g->figs.type & 0x10) ? 1 : 2)) & 7);
            g->work_index = 0;
            /* V200 area FIGD expands one pattern row, independent of DC. */
            const unsigned rows = (g->work_kind == WORK_AREA && g->model == upd72020)
                                      ? 1 : (unsigned) g->figs.dc + 1;
            if (++g->work_row >= rows * zoom)
                finish_work(g);
            else if (g->work_kind == WORK_GCHR && microcoded(g)) {
                /* Release the DDA for the three-word character row loop. */
                g->sr &= (uint8_t) ~UPD7220_SR_DRAW;
                g->work_kind    = WORK_NONE;
                g->seq.next_row = 1;
                g->seq.steps    = 0;
            } else {
                /* NEC manual 4-23: the DDA needs six clocks between rows,
                 * during which DRAW goes low. The FIFO cannot decode yet. */
                g->row_waiting = 1;
                g->sr &= (uint8_t) ~UPD7220_SR_DRAW;
                g->busy_clocks = 6;
            }
        }
        return;
    }

    switch (g->figs.type) {
        case 0:
            /* RDAT98 W: a string of dots repeats pattern bit zero on the
             * 72020. WG also changes the step of a dot following WDAT. */
            draw_dot(g, g->model == upd72020 ? 0 : i);
            if (g->model == upd72020 && g->wg)
                next_word(g, g->figs.dir, effective_pitch(g, true));
            else
                next_pixel(g, g->figs.dir);
            break;
        case 1:
            {
                int32_t  d    = g->work_error;
                unsigned base = g->work_dir;
                draw_dot(g, i);
                g->figs.dir = (uint8_t) ((base & 1)
                                             ? ((d < 0) ? ((base + 1) & 7) : base)
                                             : ((d < 0) ? base : ((base + 1) & 7)));
                /* Bit 13 of the sum selects the next vector step. */
                g->work_error = sext14((uint16_t) (d + (d < 0 ? g->figs.d1 : g->figs.d2)));
                next_pixel(g, g->figs.dir);
                break;
            }
        case 4:
            {
                unsigned oct = g->work_dir;
                if (i >= g->figs.dm)
                    draw_dot(g, i);

                /* The sign of D + D1 selects this step, even when DM
                 * suppresses the write. Only diagonal steps consume D2. */
                g->work_error  = sext14((uint16_t) (g->work_error + g->work_arc_d1));
                g->work_arc_d1 = (g->work_arc_d1 - 2) & 0x3fff;
                const bool diagonal = g->work_error < 0;
                if (diagonal) {
                    g->work_error  = sext14((uint16_t) (g->work_error + g->work_arc_d2));
                    g->work_arc_d2 = (g->work_arc_d2 - 2) & 0x3fff;
                }
                /* Odd octants start with the diagonal direction. */
                g->figs.dir = (uint8_t) ((oct & 1) == diagonal ? oct : ((oct + 1) & 7));
                next_pixel(g, g->figs.dir);
                break;
            }
        case 8:
            /* The uPD72020 tests for zero after adding D1, even when D
             * starts at zero. Some sums never reach zero before RESET. */
            draw_dot(g, g->work_index++);
            next_pixel(g, g->figs.dir);
            g->work_error = sext14((uint16_t) (g->work_error + g->figs.d1));
            if (g->work_error)
                return;

            /* DC counts the remaining sides. For a closed rectangle
             * (DC=3, DM=D) the sequence is D, D2, DM, D2. */
            g->figs.dir = (g->figs.dir + 2) & 7;
            if (!g->figs.dc) {
                finish_work(g);
                return;
            }
            g->work_error = sext14((g->figs.dc & 1) ? g->figs.d2 : g->figs.dm);
            g->figs.dc--;
            return;
        default:
            finish_work(g);
            return;
    }
    if (++g->work_index > g->figs.dc)
        finish_work(g);
}

static void
start_figure(upd7220_t *g, unsigned kind)
{
    g->work_index  = 0;
    g->work_row    = 0;
    g->work_dir    = g->figs.dir & 7;
    g->work_error  = sext14(g->figs.d);
    g->work_arc_d1 = g->figs.d1;
    g->work_arc_d2 = g->figs.d2;
    g->work_kind   = (uint8_t) kind;
    g->sr |= UPD7220_SR_DRAW;
}

static void
start_write_transfer(upd7220_t *g, uint16_t data)
{
    /* In graphics mode expand bit 0 of the positioned word over the mask,
     * so a high byte acts as 0. The 7220A CURS write gate permits raw data. */
    if (bitmap_drawing(g) && !g->wg)
        data = (data & 1) ? 0xffff : 0;

    g->work_data = data;
    start_figure(g, WORK_WDAT);
}

static void
queue_word_for_read(upd7220_t *g, uint16_t value, unsigned type)
{
    if ((type & 3) == 0) {
        fifo_push(g, (uint8_t) value, FIFO_PARAMETER);
        fifo_push(g, (uint8_t) (value >> 8), FIFO_PARAMETER);
    } else {
        fifo_push(g, (uint8_t) value, FIFO_PARAMETER);
    }
}

static void
finish_rdat_read(upd7220_t *g)
{
    /* CURD sees the step after the last read too. */
    g->transfer_words_left--;
    step_pio(g);
}

static void
rdat_fill(upd7220_t *g)
{
    unsigned type = g->transfer_type;
    if (g->transfer_words_left) {
        queue_word_for_read(g, read_vram_type(g, type), type);
        finish_rdat_read(g);
    }
    fifo_status(g);
}

static void
start_read_transfer(upd7220_t *g, unsigned type)
{
    /* RDAT takes DC words or bytes. WDAT writes its first value DC + 1 times. */
    g->transfer_type       = (uint8_t) type;
    g->transfer_words_left = g->figs.dc;
    fifo_direction(g, FIFO_READ);
}

/* EX.SYNC falls at the end of VS. TM selects HS instead of HFP as the
 * horizontal reset point and forces the first field. */
static void
slave_sync(upd7220_t *g)
{
    const bool tm = (g->wmask_control & WMASK_TM) != 0;
    if (tm)
        g->field = 0;
    if (bus_timing_valid(g))
        upd7220_set_bus_position(g, 2u * (g->aw + (tm ? g->hfp : 0)), 0);
}

static void
reset_command(upd7220_t *g, uint8_t cr)
{
    /* RESET ignores DB0 on the 7220. On the 7220A, DB0 inhibits
     * resync and only RESET3 enables the display (manual appendix E). */
    g->de     = (cr == CMD_RESET3);
    g->resync = (g->model == upd7220) || !(cr & 1);
    if (g->resync && !g->master && (g->wmask_control & WMASK_TM))
        slave_sync(g);
    /* On the V200 an idle RESET retains both CURD registers. */
    if (g->model != upd72020) {
        g->ead  = 0;
        g->mask = 0;
    }
    g->lad           = 0;
    g->wmask         = 0xffff;
    g->wmask_control = 0;
    g->wg            = 0;
    if (g->model == upd72020)
        mask_addresses(g);
    g->sr &= (uint8_t) ~(UPD7220_SR_DRAW | UPD7220_SR_DMA);
    g->dma_bytes_left = 0;
    g->dma_phase      = 0;
    g->lpen_age       = 2;
    set_drq(g, 0);
    reset_figs(g);
}

static void
start_dma(upd7220_t *g, uint8_t cr)
{
    if (g->wmask_control & WMASK_PN) {
        g->command_active = 0;
        return;
    }
    bool word_read    = (cr & 0xfcu) == CMD_DMAR;
    g->dma_type       = (uint8_t) ((cr >> 3) & 3);
    g->dma_mod        = (uint8_t) (cr & 3);
    /* NEC manual 4.21: D determines bytes per row, DC counts rows
     * minus one. For word reads D is two short and D2 is D / 2. */
    g->dma_row_bytes  = g->figs.d + (word_read ? 2 : 1);
    g->dma_row_left   = g->dma_row_bytes;
    g->dma_row_ead    = g->ead;
    g->dma_bytes_left = ((uint32_t) g->figs.dc + 1) * g->dma_row_bytes;
    g->dma_phase      = 0;
    g->sr |= UPD7220_SR_DMA;
    dma_request_update(g);
    g->command_active = 0;
}

static void
draw_figure(upd7220_t *g)
{
    switch (g->figs.type) {
        case 0:
        case 1:
        case 4:
        case 8:
            start_figure(g, WORK_FIGD);
            break;
        case 0x02:
        case 0x12:
            start_figure(g, WORK_AREA);
            break;
        default:
            finish_work(g);
            break;
    }
}

static void
set_character(upd7220_t *g, unsigned field, uint8_t data)
{
    switch (field) {
        case 1:
            g->lr = (data & 0x1f) + 1;
            g->dc = data >> 7;
            g->ce = g->model != upd7220 && (data & 0x40);
            break;
        case 2:
            g->ctop = data & 0x1f;
            g->sc   = !!(data & 0x20);
            g->br   = (g->br & 0x1c) | (data >> 6);
            break;
        case 3:
            g->br   = ((data & 7) << 2) | (g->br & 3);
            g->cbot = data >> 3;
            break;
    }
}

static void
begin_command(upd7220_t *g, uint8_t cr)
{
    /* Word transfers measured on the V200 (RDAT98 1.3 and 1.8). */
    if (g->model == upd72020) {
        if (cr == 0x10 || cr == 0x18 || cr == 0x28)
            cr = CMD_WDAT;
        else if (cr == 0xa8)
            cr = CMD_RDAT;
    } else if ((cr & 0x7c) == 0x28) {
        /* The 7220 ROM dispatches PIO B/W = 01 to the word loops.
         * Preserve MOD and leave DMA commands alone. */
        cr &= ~0x08;
    }
    g->cr             = cr;
    g->param_ptr      = 0;
    g->command_active = 1;
    memset(g->pr, 0, sizeof(g->pr));
    if ((cr & 0xe4) == CMD_WDAT)
        g->bitmap_mod = cr & 3;

    if (is_reset(g, cr)) {
        reset_command(g, cr);
        return;
    }
    if ((cr & 0xfe) == CMD_SYNC) {
        g->de     = cr & 1;
        g->resync = !g->de;
        return;
    }
    if ((cr & 0xfe) == CMD_VSYNC) {
        g->master = cr & 1;
        if (g->timing_changed)
            g->timing_changed(g->opaque);
        g->command_active = 0;
        return;
    }
    if (cr == CMD_START) {
        g->de             = 1;
        g->resync         = 0;
        g->command_active = 0;
        return;
    }
    if ((cr & 0xfe) == CMD_BLANK || (cr == CMD_BLANK2 && g->model != upd7220)) {
        g->de             = (cr == CMD_BLANK2) ? 0 : (cr & 1);
        g->resync         = cr == CMD_BLANK;
        g->command_active = g->model == upd72020 && cr != (CMD_BLANK | 1);
        return;
    }
    if ((cr & 0xf0) == CMD_PRAM) {
        g->ra_addr = cr & 0x0f;
        return;
    }
    if (cr == CMD_FIGS) {
        /* Without parameters nothing changes: the routine in the control ROM
         * starts by waiting for the first one. */
        return;
    }
    if (cr == CMD_FIGD) {
        /* The 7220/7220A control ROM selects RA8 at 59h, then loads
         * PTNL at 4Ch and PTNH at 6Bh before starting the figure. */
        if (g->model != upd72020)
            load_line_pattern(g);
        draw_figure(g);
        g->command_active = 0;
        return;
    }
    if (cr == CMD_GCHRD) {
        if ((g->figs.type & 0x0f) == 2)
            start_figure(g, WORK_GCHR);
        else
            finish_work(g);
        g->command_active = 0;
        return;
    }
    if ((cr & 0xe4) == CMD_RDAT) {
        g->bitmap_mod = cr & 3;
        start_read_transfer(g, (cr >> 3) & 3);
        g->command_active = 0;
        return;
    }
    if (cr == CMD_CURD) {
        fifo_direction(g, FIFO_READ);
        fifo_push(g, (uint8_t) g->ead, FIFO_PARAMETER);
        fifo_push(g, (uint8_t) (g->ead >> 8), FIFO_PARAMETER);
        uint8_t high = (uint8_t) (g->ead >> 16) | g->curs_high;
        if (g->options & UPD7220_OPT_CURD_HIGH)
            high |= 0xf0;
        fifo_push(g, high, FIFO_PARAMETER);
        fifo_push(g, (uint8_t) g->mask, FIFO_PARAMETER);
        fifo_push(g, (uint8_t) (g->mask >> 8), FIFO_PARAMETER);
        g->command_active = 0;
        return;
    }
    if (cr == CMD_LPRD) {
        fifo_direction(g, FIFO_READ);
        fifo_push(g, (uint8_t) g->lad, FIFO_PARAMETER);
        fifo_push(g, (uint8_t) (g->lad >> 8), FIFO_PARAMETER);
        fifo_push(g, (uint8_t) (g->lad >> 16), FIFO_PARAMETER);
        g->sr &= (uint8_t) ~UPD7220_SR_LPEN;
        g->command_active = 0;
        return;
    }
    if ((cr & 0xe4) == CMD_DMAR || (cr & 0xe4) == CMD_DMAW)
        start_dma(g, cr);
    if (cr == CMD_WMASK && g->model != upd72020)
        g->command_active = 0;
}

static void
param_complete(upd7220_t *g)
{
    g->command_active = 0;
}

static void
accept_param(upd7220_t *g, uint8_t data)
{
    uint8_t cr = g->cr;
    if (g->param_ptr < sizeof(g->pr))
        g->pr[g->param_ptr] = data;
    /* PRAM and reserved commands accept arbitrary streams. Saturate the
     * parser index so an overlong stream cannot wrap back into old fields. */
    if (g->param_ptr < sizeof(g->pr))
        g->param_ptr++;

    /* RDAT98 X: these forms accept the mode and stride, without the
     * horizontal timing change seen after SYNC or RESET. */
    const bool short_form = g->model == upd72020 &&
                            (cr == CMD_BLANK || cr == CMD_BLANK2 || cr == 0x08);
    /* 55h enters the 7220 control ROM at 2Bh, the last SYNC parameter. */
    const bool timing_tail = g->model != upd72020 && cr == 0x55;
    if (is_reset(g, cr) || (cr & 0xfe) == CMD_SYNC || short_form || timing_tail) {
        if (short_form && g->param_ptr == 2)
            g->pitch = (g->pitch & 0x100) | data;
        else
            timing_byte(g, timing_tail ? 8 : g->param_ptr, data);
        if (timing_tail || g->param_ptr == (short_form ? 2 : 8))
            param_complete(g);
        if (g->timing_changed)
            g->timing_changed(g->opaque);
        return;
    }
    if (cr == CMD_CCHAR) {
        set_character(g, g->param_ptr, data);
        if (g->param_ptr == 3)
            param_complete(g);
        return;
    }
    if (cr == CMD_ZOOM) {
        g->gchr = data & 0x0f;
        g->disp = data >> 4;
        param_complete(g);
        return;
    }
    if (cr == CMD_CURS) {
        /* CSRW in the 72020 manual. With PN set, A18/A19 occupy the
         * remaining low bits of P3 and WG moves to P4 bit 7. */
        const bool pn = (g->wmask_control & WMASK_PN) != 0;
        /* EADH and EADH' have separate strobes. ROM 12h goes on to
         * 30h even in character mode, where software may omit P3. */
        if (g->param_ptr == 1)
            g->ead = (g->ead & ~0xffu) | data;
        else if (g->param_ptr == 2)
            g->ead = ((g->ead & ~0xff00u) | ((uint32_t) data << 8)) & execution_mask(g);
        else if (g->param_ptr == 3) {
            const uint32_t high = (uint32_t) (data & 15) << 16;
            g->ead = (g->ead & 0xffff) | (high & execution_mask(g));
            /* CURD also returns the non-address bits of P3 (including WG). */
            if (g->model == upd72020)
                g->curs_high = (uint8_t) ((high & ~execution_mask(g)) >> 16);
            if (pn && (g->mode & 0x22) == 0)
                return;
            if (!pn)
                g->wg = g->model != upd7220 && (data & 8);
            g->mask = (uint16_t) (1u << (data >> 4));
            if (g->model == upd72020 && ((g->mode & 0x22) == 0x20 ||
                                        ((g->mode & 0x22) == 2 && g->wg)))
                g->mask = 1;
            if (!pn)
                param_complete(g);
        } else if (g->param_ptr == 4) {
            /* Only the extended mixed-mode form defers MASK until P4.
             * In graphics mode P3 already used the previous WG (RDAT98 P). */
            if ((g->mode & 0x22) == 0)
                g->mask = (uint16_t) (1u << (g->pr[2] >> 4));
            g->wg = data >> 7;
            param_complete(g);
        }
        return;
    }
    if ((cr & 0xf0) == CMD_PRAM) {
        g->ra[g->ra_addr] = data;
        g->ra_addr        = (g->ra_addr + 1) & 15;
        if (g->model == upd72020)
            load_line_pattern(g);
        /* PRAM accepts a stream. A new command terminates it. */
        return;
    }
    if (cr == CMD_PITCH) {
        g->pitch = (uint16_t) ((g->pitch & 0x100) | data);
        if (g->timing_changed)
            g->timing_changed(g->opaque);
        param_complete(g);
        return;
    }
    if (cr == CMD_MASK) {
        if (g->param_ptr == 1)
            g->mask = (g->mask & 0xff00) | data;
        else if (g->param_ptr == 2) {
            g->mask = (g->mask & 0xff) | ((uint16_t) data << 8);
            param_complete(g);
        }
        return;
    }
    if (cr == CMD_FIGS) {
        const unsigned p = g->param_ptr;
        if (p == 1) {
            /* RDAT98 F: consecutive FIGS on the 72020 overwrite only the
             * supplied bytes. The post-drawing reset still sets defaults. */
            if (g->model != upd72020)
                figs_defaults(g);
            g->figs.dir  = data & 7;
            g->figs.type = data >> 3;
        } else if (p <= 11) {
            uint16_t *fields[] = { &g->figs.dc, &g->figs.d, &g->figs.d2, &g->figs.d1, &g->figs.dm };
            uint16_t *field    = fields[(p - 2) >> 1];

            /* The 7220 ROM reuses P4/P5 at 02h -> 62h and 22h -> 4Fh
             * to load D2 a byte at a time. P6/P7 overwrite it in turn.
             * The V200 gives the same result (RDAT98 1.4 M5/M6). */
            const uint16_t keep = (p & 1) ? 0x00ff : 0x3f00;
            const uint16_t part = (p & 1) ? (data & 0x3f) << 8 : data;
            *field = (*field & keep) | part;
            if (p == 4 || p == 5)
                g->figs.d2 = (g->figs.d2 & keep) | part;
            if (p == 3)
                g->figs.gd = !!(data & 0x40);
        }
        return;
    }
    if ((cr & 0xe4) == CMD_WDAT) {
        unsigned type = (cr >> 3) & 3;
        unsigned need = (cr & 0x10) ? 1u : 2u;
        if (type == 1)
            return; /* Untested 72020 B/W = 01 forms with MOD set. */
        if (g->model != upd72020 && type == 0 && g->param_ptr == 1)
            g->pattern = (g->pattern & 0xff00) | data;
        if (g->param_ptr == need) {
            uint16_t w;
            if (type == 0)
                w = (uint16_t) (g->pr[0] | ((uint16_t) g->pr[1] << 8));
            else if (type == 3)
                w = (uint16_t) g->pr[0] << 8;
            else
                w = g->pr[0];

            /* The 7220 word loop assembles PATL/PATH before drawing.
             * A byte transfer loads zero into the unused half. */
            if (g->model == upd72020 && need == 1)
                g->pattern = (g->pattern & 0xff00) | g->pr[0];
            else
                g->pattern = w;

            start_write_transfer(g, w);
            /* Hardware keeps WDAT selected; another datum may follow. */
            g->param_ptr = 0;
        }
        return;
    }
    if (cr == CMD_WMASK && g->param_ptr == 3) {
        g->wmask         = g->pr[0] | ((uint16_t) g->pr[1] << 8);
        g->wmask_control = data & (WMASK_PN | WMASK_TM | WMASK_DTE | WMASK_CY);
        mask_addresses(g);
        if (data & WMASK_DTE) {
            g->lpen_level = g->lpen_high_clocks = 0;
            g->lpen_age = 2;
        }
        param_complete(g);
    }
}

void
upd7220_init(upd7220_t *g, upd7220_model_t model, void *opaque,
             upd7220_vram_read_cb rd, upd7220_vram_write_cb wr)
{
    memset(g, 0, sizeof(*g));
    g->model      = model;
    g->opaque     = opaque;
    g->vram_read  = rd ? rd : dummy_read;
    g->vram_write = wr ? wr : dummy_write;
    upd7220_reset(g);
}

void
upd7220_reset(upd7220_t *g)
{
    upd7220_model_t           model              = g->model;
    void                     *opaque             = g->opaque;
    upd7220_vram_read_cb      rd                 = g->vram_read;
    upd7220_vram_write_cb     wr                 = g->vram_write;
    upd7220_timing_changed_cb tc                 = g->timing_changed;
    upd7220_signal_cb         drq                = g->drq_changed;
    uint32_t                  options            = g->options;
    uint8_t                   bus_timing_enabled = g->bus_timing_enabled;

    if (drq && (g->sr & UPD7220_SR_DMA))
        drq(opaque, 0);

    memset(g, 0, offsetof(upd7220_t, control));
    g->model              = model;
    g->opaque             = opaque;
    g->vram_read          = rd ? rd : dummy_read;
    g->vram_write         = wr ? wr : dummy_write;
    g->timing_changed     = tc;
    g->drq_changed        = drq;
    g->options            = options;
    g->bus_timing_enabled = bus_timing_enabled;
    g->fifo_dir           = FIFO_WRITE;
    g->sr                 = UPD7220_SR_EMPTY;
    g->mask               = 0xffff;
    g->wmask              = 0xffff;
    g->lr                 = 1;
    g->lpen_age           = 2;
    reset_figs(g);
    fifo_clear(g);
}

/* Both supported chips use the same dump. A bad transcription can still
 * have a valid entry point and 14-bit words. Check the original byte order. */
static uint32_t
microcode_crc32(const uint8_t *rom)
{
    uint32_t crc = 0xffffffffu;
    for (unsigned i = 0; i < UPD7220_ROM_SIZE; i++) {
        crc ^= rom[i];
        for (unsigned bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    return ~crc;
}

bool
upd7220_set_microcode(upd7220_t *g, const uint8_t *rom, size_t size)
{
    if ((g->model != upd7220 && g->model != upd7220a) || g->busy_clocks ||
        g->command_active || g->work_kind || g->fifo_count || g->read_ready ||
        g->read_clocks || g->seq.roa || g->transfer_words_left || (g->sr & UPD7220_SR_DMA))
        return false;

    if (!rom && !size) {
        memset(g->control, 0, sizeof(g->control));
        return true;
    }
    if (!rom || size != UPD7220_ROM_SIZE || !(rom[2 * UCODE_ENTRY] | rom[2 * UCODE_ENTRY + 1]))
        return false;
    for (unsigned i = 1; i < size; i += 2)
        if (rom[i] & 0xc0)
            return false;
    if (microcode_crc32(rom) != 0xb984efeau)
        return false;

    for (unsigned i = 0; i < size; i += 2)
        g->control[i / 2] = rom[i] | ((uint16_t) rom[i + 1] << 8);
    return true;
}

void
upd7220_set_options(upd7220_t *g, unsigned options)
{
    g->options = options;
    dma_request_update(g);
}

/* The control store is 128 little-endian 14-bit words. The low seven
 * bits double as part of the instruction and as a rotated next address.
 * The FIFO flag, RESET decoder, DMA handshake, memory bus and DDA are
 * outside the sequencer. No host opcode table selects a microprogram. */
static uint8_t
micro_next(uint16_t word)
{
    return ((word & 1) << 6) | ((word >> 1) & 0x3f);
}

static uint8_t
micro_ra(uint16_t word)
{
    return ((word >> 6) & 14) | ((word >> 7) & 1);
}

static void
micro_begin(upd7220_t *g, uint8_t command)
{
    g->seq            = (upd7220_sequencer_t) { .roa = UCODE_ENTRY, .acc = command, .bus = command };
    g->cr             = command;
    g->command_active = 1;
    g->param_ptr      = 0;
    memset(g->pr, 0, sizeof(g->pr));
    if (is_reset(g, command))
        reset_command(g, command);
}

static void
micro_schedule(upd7220_t *g)
{
    upd7220_sequencer_t *u    = &g->seq;
    uint16_t             word = g->control[u->roa];

    /* Bound internal loops such as 62h (45h -> 52h -> 45h). The command
     * input still recognizes RESET ahead of the stalled FIFO. */
    if (u->roa && u->steps >= 64)
        return;

    /* ROA6 low marks a FIFO boundary. READ RUN and character row
     * changes inhibit F->A. Upper-bank loads reuse A (e.g. D -> D2). */
    bool pop = !(u->roa & 0x40) && !u->reading && !u->next_row &&
               ((word & 0x3800) == 0x0800 || (word & 0x3fc0) == 0x0040);
    if (!u->roa || pop) {
        uint8_t data;
        int     flag;
        if (g->fifo_dir != FIFO_WRITE || !g->fifo_count)
            return;
        fifo_pop(g, &data, &flag);
        if (flag == FIFO_COMMAND)
            micro_begin(g, data);
        else if (pop) {
            u->bus   = data;
            u->acc   = data;
            u->steps = 0;
            if (g->param_ptr < sizeof(g->pr))
                g->param_ptr++;
        }
    } else if ((word & 0x3000) == 0x1000 && g->fifo_dir == FIFO_READ && g->fifo_count == 16)
        return;

    g->pending_valid = 1;
    g->busy_clocks   = 2;
}

static void
micro_write(upd7220_t *g, unsigned reg, uint8_t data)
{
    upd7220_sequencer_t *u = &g->seq;
    /* Block 2 decodes bit 5 as well. Block 1 uses only bits 11..6. */
    switch (reg < 0x50 ? reg : reg & ~1u) {
        case 0x40:
            g->pitch = (g->pitch & 0x100) | data;
            if (g->timing_changed)
                g->timing_changed(g->opaque);
            break;
        case 0x41: case 0x42: case 0x4a: case 0x44:
        case 0x46: case 0x4c: case 0x4e: case 0x48: {
            /* Map the ROM's timing register strobes to SYNC parameters. */
            static const uint8_t param[] = { 1, 2, 0, 4, 0, 5, 0, 8, 0, 3, 0, 6, 0, 7 };
            unsigned p = param[reg - 0x41];
            g->pr[p - 1] = data;
            timing_byte(g, p, data);
            if (g->timing_changed)
                g->timing_changed(g->opaque);
            break;
        }
        case 0x43: g->ra[g->ra_addr & 15] = data; break;
        case 0x45: g->ra_addr = data & 15; break;
        case 0x47: /* DB -> ROA overrides the normal next address. */
            u->roa = ((data & 63) << 1) | ((data >> 6) & 1);
            break;
        case 0x49: g->ead = (g->ead & ~0xffu) | data; break;
        case 0x4b:
            g->ead = ((g->ead & ~0xff00u) | ((uint32_t) data << 8)) & execution_mask(g);
            break;
        case 0x4d:
            g->ead  = ((g->ead & 0xffff) | ((uint32_t) (data & 3) << 16)) & address_mask(g);
            g->mask = 1; /* The RC/WAIT loop advances this dot mask. */
            g->wg   = g->model == upd7220a && (data & 8);
            break;
        case 0x50:
            if (!is_reset(g, g->cr)) {
                /* The 7220A adds EX.DISP (DB3). When clear it blanks
                 * the output without restarting sync, as in BLANK2. */
                const bool enabled = g->model == upd7220 || (data & 8);
                g->de              = enabled && (data & 1);
                g->resync          = enabled && !g->de;
            }
            break;
        case 0x52: g->pattern = (g->pattern & 0xff00) | data; break;
        case 0x56: g->pattern = (g->pattern & 0xff) | ((uint16_t) data << 8); break;
        case 0x58: set_character(g, 3, data); break;
        case 0x5a: set_character(g, 1, data); break;
        case 0x5c: set_character(g, 2, data); break;
        case 0x5e:
            figs_defaults(g);
            g->figs.dir  = data & 7;
            g->figs.type = data >> 3;
            break;
        case 0x60:
            g->master = data & 1;
            if (g->timing_changed)
                g->timing_changed(g->opaque);
            break;
        case 0x62:
            g->bitmap_mod = data & 3;
            u->dma        = !!(data & 4);
            break;
        case 0x64: g->mask = (g->mask & 0xff) | ((uint16_t) data << 8); break;
        case 0x66: g->mask = (g->mask & 0xff00) | data; break;
        case 0x68:
            g->gchr = data & 15;
            g->disp = data >> 4;
            break;
        case 0x6c: case 0x6e:
        case 0x70: case 0x72:
        case 0x74: case 0x76:
        case 0x78: case 0x7a:
        case 0x7c: case 0x7e: {
            uint16_t *fields[] = { &g->figs.dc, &g->figs.dm, &g->figs.d2, &g->figs.d, &g->figs.d1 };
            uint16_t *field    = fields[(reg - 0x6c) >> 2];
            if (reg & 2)
                *field = (*field & 0x3f00) | data;
            else {
                *field = (*field & 0xff) | ((uint16_t) (data & 0x3f) << 8);
                if (field == &g->figs.dc)
                    g->figs.gd = !!(data & 0x40);
            }
            break;
        }
    }
}

static void
micro_read(upd7220_t *g, unsigned source)
{
    uint32_t value;
    switch (source) {
        case 0: case 1: value = g->dbin; break;
        case 2: case 3: value = g->mask; break;
        case 4: case 5: case 6: value = g->ead; break;
        case 8: case 9: case 10:
            value = g->lad;
            if (source == 10)
                g->sr &= (uint8_t) ~UPD7220_SR_LPEN;
            break;
        default: return;
    }
    unsigned byte = source < 4 ? source & 1 : source & 3;
    fifo_direction(g, FIFO_READ);
    fifo_push(g, (uint8_t) (value >> (8 * byte)), FIFO_PARAMETER);
}

static void
micro_draw(upd7220_t *g)
{
    upd7220_sequencer_t *u = &g->seq;
    if (u->lanes) {
        /* The ROM can reach the same write loop through several aliases. */
        start_write_transfer(g, g->pattern);
        u->lanes = 0;
    } else if (!u->roa)
        draw_figure(g);
    else if (u->next_row) {
        u->next_row  = 0;
        g->work_kind = WORK_GCHR;
        g->sr |= UPD7220_SR_DRAW;
    } else if ((g->figs.type & 15) == 2)
        start_figure(g, WORK_GCHR);
    else {
        u->roa = 0;
        finish_work(g);
    }
}

static void
micro_internal(upd7220_t *g, uint16_t word)
{
    upd7220_sequencer_t *u = &g->seq;
    if (word & 0x400)
        g->ra_addr = micro_ra(word);
    else if (word & 0x200) {
        u->bus = g->ra[g->ra_addr & 15];
        switch (word & 0x3e0) {
            case 0x220: { /* Character shifter, backwards through RA15..8. */
                unsigned row = u->next_row ? g->work_row : 0;
                g->pattern   = u->bus * 0x101u;
                if ((row + 1) % (g->gchr + 1) == 0)
                    g->ra_addr = 8 | ((g->ra_addr - 1) & 7);
                return;
            }
            case 0x3c0: micro_write(g, 0x52, u->bus); break;
            case 0x380: micro_write(g, 0x56, u->bus); break;
        }
        g->ra_addr = (g->ra_addr + 1) & 15;
    } else if (word & 0x100) {
        switch (word & 0x1c0) {
            case 0x100: g->mask = rotl16(g->mask); break;
            case 0x140: u->roa = 0; break;
            case 0x180: micro_draw(g); break;
            case 0x1c0:
                if (!u->reading) {
                    /* Reserve FIFO space for the DBIN strobes that follow. */
                    uint16_t first  = g->control[u->roa];
                    uint16_t second = g->control[micro_next(first)];
                    bool     pair   = (second & 0x3f80) == 0x1080;
                    u->reading      = 1;
                    start_read_transfer(g, pair ? 0 : 2 + ((first >> 7) & 1));
                }
                if (g->transfer_words_left)
                    u->read_wait = 1;
                else
                    u->roa = 0;
                break;
        }
    } else if (word & 0x80)
        u->bus = 0; /* Q supplies the unused byte for a single-lane write. */
    else if (word & 0x40)
        u->acc = u->bus;
}

static void
micro_step(upd7220_t *g)
{
    upd7220_sequencer_t *u = &g->seq;
    if (!u->roa)
        return; /* stray parameter */

    uint8_t  address = u->roa;
    uint16_t word    = g->control[address];
    u->roa           = micro_next(word);
    u->steps++;
    if (word & 0x2000) {
        unsigned rc  = (((word >> 4) & 31) << 3) | ((word >> 9) & 7);
        unsigned sum = u->acc + rc;
        u->roa |= sum >> 8;
        if (word & 0x1000)
            u->acc = (uint8_t) sum;
        u->bus = u->acc;
    } else if (word & 0x1000)
        micro_read(g, (word >> 7) & 15);
    else if (word & 0x800) {
        unsigned reg = (word >> 5) & 0x7f;
        if (!(address & 0x40)) {
            if ((reg & ~1u) == 0x52)
                u->lanes |= 1;
            if ((reg & ~1u) == 0x56)
                u->lanes |= 2;
        }
        micro_write(g, reg, u->bus);
    } else
        micro_internal(g, word);

    if (u->dma && !(g->control[u->roa] & 0x2000)) {
        /* The DMA pins take over at the data phase of the transfer. */
        u->roa = 0;
        start_dma(g, g->cr);
    }
    if (!g->control[u->roa])
        u->roa = 0;
    g->command_active = !!u->roa;
    if (!u->roa && g->fifo_dir == FIFO_READ)
        schedule_read_latch(g);
}

/* DBIN drives up to two FIFO bytes during a granted memory cycle. Commit
 * those strobes at its trailing edge. Charging the FIFO and pad words as
 * extra bus cycles lets the EC 1834 change its font latch between reads. */
static void
micro_rdat(upd7220_t *g)
{
    upd7220_sequencer_t *u = &g->seq;
    g->dbin      = g->vram_read(g->opaque, g->ead);
    u->read_wait = 0;
    u->steps     = 0;
    finish_rdat_read(g);

    for (unsigned i = 0; i < 2 && u->roa; i++) {
        uint16_t word = g->control[u->roa];
        if ((word & 0x3f00) == 0x1000) {
            if (g->fifo_count == 16)
                return;
        } else if (word & 0x3fc0)
            break;
        micro_step(g); /* DBINL/H or SYNC_PAD */
    }
    if ((g->control[u->roa] & 0x3fc0) == 0x01c0)
        micro_step(g); /* RDAT_EXEC requests the next grant */
}

/* Run SCROLL at the board's latch point. Local ROA and RA leave the
 * interrupted command intact. Only the frame entry reloads RA from ROM. */
static void
micro_scroll(upd7220_t *g, unsigned area)
{
    uint8_t roa          = area ? UCODE_PARTITION : UCODE_FRAME;
    uint8_t ra           = area * 4;
    uint8_t partition[4] = { 0 };

    for (unsigned i = 0; i < 16; i++) {
        uint16_t word = g->control[roa];
        if ((word & 0x3c00) == 0x0400)
            ra = micro_ra(word);
        else if ((word & 0x3e00) == 0x0200) {
            switch ((word >> 6) & 7) {
                case 3: partition[0] = g->ra[ra]; break; /* DADL */
                case 2: partition[1] = g->ra[ra]; break; /* DADH */
                case 5: partition[2] = g->ra[ra]; break; /* SLL */
                case 4: partition[3] = g->ra[ra]; break; /* SLH */
            }
            ra = (ra + 1) & 15;
        } else if ((word & 0x3fc0) == 0x0140) {
            /* SCROLL_RET is decoded from the word, not its target. */
            memcpy(&g->ra_display[area * 4], partition, sizeof(partition));
            return;
        } else
            return;
        roa = micro_next(word);
    }
}

/* Start the next byte or memory cycle only when its predecessor finished.
 * RDAT stalls on a full output FIFO; writes can turn it around immediately. */
static void
engine_schedule(upd7220_t *g)
{
    if (g->busy_clocks)
        return;
    if (g->work_kind != WORK_NONE) {
        /* Let an already granted cycle finish before LPEN/DW takes the bus. */
        if (g->host_bus_requested || (g->work_kind != WORK_RDAT && g->draw_wait_enabled &&
                                      g->lpen_high_clocks >= LPEN_WAIT_CLOCKS))
            return;
        g->busy_clocks = memory_wait(g);
        g->bus_waiting = (uint8_t) !!g->busy_clocks;
        if (!g->busy_clocks)
            g->busy_clocks = memory_cost(g);
    } else if (microcoded(g) && !g->seq.read_wait) {
        if (!(g->sr & UPD7220_SR_DMA))
            micro_schedule(g);
    } else if (g->fifo_dir == FIFO_READ) {
        unsigned bytes = g->transfer_type == 0 ? 2 : 1;
        if (g->transfer_words_left && g->fifo_count <= 16 - bytes) {
            if (g->host_bus_requested)
                return;
            g->work_kind   = WORK_RDAT;
            g->busy_clocks = memory_wait(g);
            g->bus_waiting = (uint8_t) !!g->busy_clocks;
            if (!g->busy_clocks)
                g->busy_clocks = memory_cost(g);
        }
    } else if (!(g->sr & UPD7220_SR_DMA) && g->fifo_count) {
        int flag;
        fifo_pop(g, &g->pending_byte, &flag);
        g->pending_valid   = 1;
        g->pending_command = (uint8_t) (flag == FIFO_COMMAND);
        if (g->pending_command && (g->pending_byte == CMD_FIGD || g->pending_byte == CMD_GCHRD))
            g->sr |= UPD7220_SR_DRAW;
        g->busy_clocks = g->pending_command ? command_cost(g->pending_byte)
                                            : parameter_cost(g);
    }
}

void
upd7220_write(upd7220_t *g, unsigned offset, uint8_t data)
{
    const bool command = !!(offset & 1);
    /* On the V200, 08h also preempts a FIGD (RDAT98 1.8 key 5). */
    const bool abort_figure = g->model == upd72020 && data == 0x08 &&
                              (g->work_kind == WORK_FIGD || g->work_kind == WORK_AREA ||
                               (g->pending_valid && g->pending_command && g->pending_byte == CMD_FIGD));
    if (command && (is_reset(g, data) || abort_figure)) {
        /* RESET has a dedicated decoder ahead of the FIFO (manual 5-2), so
         * it can recover a full FIFO or an in-progress drawing/read/DMA. */
        fifo_clear(g);
        g->fifo_dir            = FIFO_WRITE;
        g->pending_valid       = 0;
        g->bus_waiting         = 0;
        g->row_waiting         = 0;
        g->work_kind           = WORK_NONE;
        g->transfer_words_left = g->dma_bytes_left = 0;
        g->sr &= (uint8_t) ~(UPD7220_SR_DRAW | UPD7220_SR_DMA);
        set_drq(g, 0);
        if (microcoded(g)) {
            micro_begin(g, data);
            g->busy_clocks = 0;
            engine_schedule(g);
        } else {
            begin_command(g, data);
            g->busy_clocks = command_cost(data);
        }
        return;
    }
    if (g->fifo_dir == FIFO_READ) {
        /* An opcode aborts RDAT even when the read FIFO is full. A stray
         * parameter is not an opcode and must not destroy its output. */
        if (!command)
            return;
        g->transfer_words_left = 0;
        if (g->work_kind == WORK_RDAT) {
            g->work_kind   = WORK_NONE;
            g->busy_clocks = 0;
            g->bus_waiting = 0;
        }
        if (microcoded(g)) {
            g->seq            = (upd7220_sequencer_t) { 0 };
            g->busy_clocks    = 0;
            g->pending_valid  = 0;
            g->command_active = 0;
        }
        fifo_direction(g, FIFO_WRITE);
    }
    fifo_push(g, data, command ? FIFO_COMMAND : FIFO_PARAMETER);
    engine_schedule(g);
}

uint8_t
upd7220_read(upd7220_t *g, unsigned offset)
{
    if (!(offset & 1)) {
        fifo_status(g);
        /* SYNC/RESET P6's VH bit selects the source of status bit 6. */
        if (g->vh)
            return (uint8_t) ((g->sr & ~UPD7220_SR_HBLANK) | (g->vblank ? UPD7220_SR_HBLANK : 0));
        return g->sr;
    }
    /* Reading before DRDY must not turn around and erase queued commands. */
    if (!g->read_ready)
        return 0xff;
    uint8_t value = g->read_data;
    g->read_ready = 0;
    fifo_status(g);
    schedule_read_latch(g);
    return value;
}

static void
complete_dma_byte(upd7220_t *g)
{
    g->dma_row_left--;
    if (--g->dma_bytes_left == 0) {
        g->sr &= (uint8_t) ~UPD7220_SR_DMA;
        set_drq(g, 0);
        engine_schedule(g);
    } else if (!g->dma_row_left) {
        /* Each row starts one perpendicular step from the previous origin.
         * The NEC DMA orientation table uses DIR-2 for this step. */
        g->ead = g->dma_row_ead;
        next_word(g, (g->figs.dir + 6u) & 7u, effective_pitch(g, false));
        g->dma_row_ead  = g->ead;
        g->dma_row_left = g->dma_row_bytes;
        g->dma_phase    = 0;
    } else if (!g->dma_phase) {
        next_word(g, g->figs.dir, effective_pitch(g, false));
    }
}

void
upd7220_dack_write(upd7220_t *g, uint8_t data)
{
    if (!(g->sr & UPD7220_SR_DMA) || !g->dma_bytes_left || !g->dma_drq)
        return;

    if ((g->dma_type & 3) == 0) {
        if (!g->dma_phase) {
            g->dma_data  = data;
            g->dma_phase = 1;
        } else {
            g->dma_data |= (uint16_t) data << 8;
            write_vram_op(g, 0, g->dma_mod, g->dma_data, g->mask);
            g->dma_phase = 0;
        }
    } else {
        uint16_t w = ((g->dma_type & 3) == 3) ? (uint16_t) data << 8 : data;
        write_vram_op(g, g->dma_type, g->dma_mod, w, g->mask);
    }
    complete_dma_byte(g);
}

uint8_t
upd7220_dack_read(upd7220_t *g)
{
    if (!(g->sr & UPD7220_SR_DMA) || !g->dma_bytes_left || !g->dma_drq)
        return 0xff;

    uint16_t v = g->vram_read(g->opaque, g->ead);
    uint8_t  out;
    if ((g->dma_type & 3) == 0) {
        out = g->dma_phase ? (uint8_t) (v >> 8) : (uint8_t) v;
        g->dma_phase ^= 1;
    } else {
        out = ((g->dma_type & 3) == 3) ? (uint8_t) (v >> 8) : (uint8_t) v;
    }
    complete_dma_byte(g);
    return out;
}

void
upd7220_lpen(upd7220_t *g, int level, uint32_t current_word_addr)
{
    /* The pin is an output while DT generation is enabled. */
    if (g->wmask_control & WMASK_DTE)
        return;
    uint8_t now = (uint8_t) !!level;
    if (now && !g->lpen_level && !g->draw_wait_enabled) {
        uint32_t addr = current_word_addr & address_mask(g);
        if (g->lpen_age == 1 && g->lpen_addr == addr &&
            g->lpen_hclock == g->bus_hclock && g->lpen_line == g->bus_line) {
            g->lad = addr;
            g->sr |= UPD7220_SR_LPEN;
        }
        g->lpen_addr   = addr;
        g->lpen_hclock = g->bus_hclock;
        g->lpen_line   = g->bus_line;
        g->lpen_age    = 0;
    }
    g->lpen_level = now;
    if (!now) {
        g->lpen_high_clocks = 0;
        engine_schedule(g);
    }
}

void
upd7220_set_retrace(upd7220_t *g, int hblank, int vsync, int vblank)
{
    g->vblank = !!vblank;
    if (vsync && !(g->sr & UPD7220_SR_VSYNC)) {
        if (g->lpen_age < 2)
            g->lpen_age++;
        if (g->mode & 8)
            g->field ^= 1;
    }
    if (!vsync && (g->sr & UPD7220_SR_VSYNC) && !g->master && (g->resync || g->ce))
        slave_sync(g);
    if (hblank)
        g->sr |= UPD7220_SR_HBLANK;
    else
        g->sr &= (uint8_t) ~UPD7220_SR_HBLANK;
    if (vsync)
        g->sr |= UPD7220_SR_VSYNC;
    else
        g->sr &= (uint8_t) ~UPD7220_SR_VSYNC;
}

int
upd7220_blank_active(const upd7220_t *g)
{
    if (!g->de || g->vblank || (g->sr & UPD7220_SR_HBLANK))
        return 1;
    /* GDC mode 1 and all DT modes mask drawing-induced blanking. */
    return !(g->mode & 0x10) && !(g->wmask_control & (WMASK_DTE | WMASK_CY)) &&
           (g->sr & UPD7220_SR_DRAW);
}

void
upd7220_advance(upd7220_t *g, uint32_t clocks)
{
    engine_schedule(g);
    while (clocks) {
        uint32_t step = upd7220_next_event(g);
        if (!step || step > clocks)
            step = clocks;
        clocks -= step;
        bus_advance(g, step);
        if (g->lpen_level && g->lpen_high_clocks < LPEN_WAIT_CLOCKS) {
            uint32_t remaining = LPEN_WAIT_CLOCKS - g->lpen_high_clocks;
            g->lpen_high_clocks += (uint8_t) (step < remaining ? step : remaining);
        }
        if (g->read_clocks && !(g->read_clocks -= step)) {
            int flag;
            g->read_ready = (uint8_t) fifo_pop(g, &g->read_data, &flag);
            fifo_status(g);
        }
        if (g->busy_clocks && !(g->busy_clocks -= step)) {
            if (g->row_waiting) {
                g->row_waiting = 0;
                g->sr |= UPD7220_SR_DRAW;
            } else if (g->bus_waiting) {
                g->bus_waiting = 0;
            } else if (g->pending_valid) {
                uint8_t byte     = g->pending_byte;
                bool    command  = !!g->pending_command;
                g->pending_valid = 0;
                if (microcoded(g))
                    micro_step(g);
                else if (command)
                    begin_command(g, byte);
                else if (g->command_active)
                    accept_param(g, byte);
            } else if (g->work_kind == WORK_RDAT) {
                if (microcoded(g))
                    micro_rdat(g);
                else
                    rdat_fill(g);
                g->work_kind = WORK_NONE;
            } else if (g->work_kind != WORK_NONE) {
                figure_step(g);
            }
        }
        /* A DREQ callback may schedule more work at this clock edge. */
        dma_request_update(g);
        engine_schedule(g);
    }
}

uint32_t
upd7220_next_event(const upd7220_t *g)
{
    uint32_t next = dma_bus_event(g);
    if (g->busy_clocks && (!next || g->busy_clocks < next))
        next = g->busy_clocks;
    if (g->read_clocks && (!next || g->read_clocks < next))
        next = g->read_clocks;
    return next;
}

static uint32_t
display_mask(const upd7220_t *g, int text)
{
    if (text && g->model == upd7220)
        return 0x1fffu;
    return address_mask(g);
}

static void
decode_partition(const uint8_t *ra, unsigned index, uint32_t sad_mask,
                 upd7220_partition_t *out)
{
    const uint8_t *p = &ra[(index & 3) * 4];

    out->sad = (p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16)) & sad_mask;
    out->len = (uint16_t) (((p[3] & 0x3f) << 4) | (p[2] >> 4));
    out->im  = (uint8_t) ((p[3] >> 6) & 1);
    out->wd  = (uint8_t) ((p[3] >> 7) & 1);
}

void
upd7220_get_graphics_partition(const upd7220_t *g, unsigned index,
                               upd7220_partition_t *out)
{
    decode_partition(g->ra, index, display_mask(g, 0), out);
}

void
upd7220_get_text_partition(const upd7220_t *g, unsigned index,
                           upd7220_partition_t *out)
{
    decode_partition(g->ra, index, display_mask(g, 1), out);
}

void
upd7220_latch_partitions(upd7220_t *g, unsigned areas)
{
    for (unsigned area = 0; area < 4; area++) {
        if (!(areas & (1u << area)))
            continue;
        if (microcoded(g))
            micro_scroll(g, area);
        else
            memcpy(&g->ra_display[area * 4], &g->ra[area * 4], 4);
    }
}

void
upd7220_get_latched_graphics_partition(const upd7220_t *g, unsigned index,
                                       upd7220_partition_t *out)
{
    decode_partition(g->ra_display, index, display_mask(g, 0), out);
}

void
upd7220_get_latched_text_partition(const upd7220_t *g, unsigned index,
                                   upd7220_partition_t *out)
{
    decode_partition(g->ra_display, index, display_mask(g, 1), out);
}

static int
display_line(const upd7220_t *g, const uint8_t *ra, unsigned line, upd7220_display_line_t *out)
{
    const int      text  = (g->mode & 0x22) == 0x20;
    const int      mixed = (g->mode & 0x22) == 0x00;
    const unsigned zoom  = (unsigned) g->disp + 1u;
    const uint32_t bits  = display_mask(g, text);
    /* SCROLL can use all four areas for characters. Graphics drawing
     * uses RA8..RA15 for its pattern, including in mixed mode. */
    unsigned       areas = (text || mixed) ? 4 : 2;
    unsigned       first = 0;

    /* Zoom repeats every line, so count in unzoomed lines from here on. */
    line /= zoom;
    for (unsigned index = 0; index < areas; index++) {
        upd7220_partition_t area;
        decode_partition(ra, index, bits, &area);
        if (mixed && area.im) {
            if (index >= 2)
                break;
            areas = 2;
        }
        const unsigned len = area.len ? area.len : (text ? 0u : 1024u);
        if (line - first >= len) {
            first += len;
            continue;
        }

        /* An image area in mixed mode is scanned once per line; everywhere
         * else CCHAR sets the lines per row (Design Manual 2.9.1). IM makes
         * the address advance every other display cycle. In graphics mode it
         * has no influence on the rows. */
        const int      hold  = !text && area.im;
        const unsigned lr    = (mixed && area.im) || !g->lr ? 1u : g->lr;
        const unsigned phase = first % lr;
        const unsigned pos   = phase + line - first;
        const uint32_t pitch = hold ? g->pitch >> 1 : g->pitch;
        const unsigned cycle = zoom << hold;

        out->step      = (uint8_t) (area.wd + 1u);
        out->addr      = (area.sad + (pos / lr) * pitch) & bits;
        out->words     = (uint16_t) (((g->aw + cycle - 1u) / cycle) * out->step);
        out->area      = (uint8_t) index;
        out->row_line  = (uint8_t) (pos % lr);
        out->character = (uint8_t) (text || (mixed && !area.im));
        return 1;
    }
    return 0;
}

int
upd7220_get_display_line(const upd7220_t *g, unsigned line,
                          upd7220_display_line_t *out)
{
    return display_line(g, g->ra_display, line, out);
}

int
upd7220_cursor_visible(const upd7220_t *g, const upd7220_display_line_t *line,
                       uint32_t addr, uint32_t frame)
{
    const uint32_t bits = display_mask(g, (g->mode & 0x22) == 0x20);

    if (!g->de || !g->dc || !line->character || ((addr ^ g->ead) & bits))
        return 0;
    if (line->row_line < g->ctop || line->row_line > g->cbot)
        return 0;
    /* On and off for 2 * BR frames each. */
    return g->sc || !((frame / (2u * (g->br ? g->br : 1u))) & 1u);
}
