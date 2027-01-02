/* NEC PC-98 EGC, GRCG and planar graphics VRAM. */

#include <string.h>
#include "vid_pc98_core.h"

/*
 * On the VX the EGC sits between both bus masters (CPU and graphics GDC)
 * and planar VRAM. Its compatibility mode supplies the GRCG functions.
 */
static unsigned
gdc_plane(uint32_t addr)
{
    /* PC-98 GDC linear GVRAM order is E, B, R, G.  CPU aperture order is
     * B/R/G at A8000/B0000/B8000 with E at E0000. */
    static const uint8_t order[4] = { PC98_PLANE_E, PC98_PLANE_B, PC98_PLANE_R, PC98_PLANE_G };
    return order[(addr >> 14) & 3];
}

static void charger_write(pc98_video_t *v, unsigned page, unsigned plane,
                          uint16_t off, uint16_t data, uint16_t mem_mask,
                          bool gdc, const uint16_t captured[4]);

uint16_t
pc98_gvram_gdc_read(void *opaque, uint32_t addr)
{
    pc98_video_t *v    = (pc98_video_t *) opaque;
    /* A6h selects the drawing bank for both CPU and GDC accesses. EAD
     * selects a plane and word within that bank. */
    unsigned      page = v->cpu_page & 1;
    /* With the charger active, the GDC's read/modify/write reads see zero.
     * This prevents its preliminary read from feeding the CPU shifter or
     * contaminating the pixel mask it subsequently presents to the EGC.
     * PC-9801 Programmer's Bible, p.464 (GDC drawing through EGC). */
    if (v->grcg.mode & 0x80)
        return 0;
    return v->gvram[page][gdc_plane(addr)][addr & 0x3fff];
}

void
pc98_gvram_gdc_write(void *opaque, uint32_t addr, uint16_t data)
{
    pc98_video_t *v    = (pc98_video_t *) opaque;
    unsigned      page = v->cpu_page & 1;
    charger_write(v, page, gdc_plane(addr), (uint16_t) (addr & 0x3fff),
                  data, 0xffff, true, NULL);
}

static uint8_t
bitrev8(uint8_t x)
{
    x = (uint8_t) (((x & 0x55) << 1) | ((x >> 1) & 0x55));
    x = (uint8_t) (((x & 0x33) << 2) | ((x >> 2) & 0x33));
    x = (uint8_t) ((x << 4) | (x >> 4));
    return x;
}

static uint16_t
egc_bus_mask(uint16_t x)
{
    /* EGC bit numbering is reversed within each byte on the x86 bus. */
    return (uint16_t) (bitrev8((uint8_t) x) | ((uint16_t) bitrev8((uint8_t) (x >> 8)) << 8));
}

static uint16_t
direct_word(const pc98_video_t *v, unsigned page, unsigned plane, uint16_t off)
{
    return v->gvram[page & 1][plane & 3][off & 0x3fff];
}

static void
direct_word_write(pc98_video_t *v, unsigned page, unsigned plane, uint16_t off,
                  uint16_t data, uint16_t mem_mask)
{
    uint16_t *p = &v->gvram[page & 1][plane & 3][off & 0x3fff];
    *p          = (uint16_t) ((*p & ~mem_mask) | (data & mem_mask));
}

static uint16_t
color_pattern(const pc98_video_t *v, unsigned plane)
{
    switch ((v->egc.regs[1] >> 13) & 3) {
        case 1:
            return v->egc.bg[plane & 3];
        case 2:
            return v->egc.fg[plane & 3];
        default:
            return v->egc.pat[plane & 3];
    }
}

uint16_t
pc98_egc_rop(uint8_t truth, uint16_t src, uint16_t pat, uint16_t dst)
{
    /* NEC's truth-table address order is S,D,P.  Build the result in parallel
     * over all sixteen pixel bits instead of looping pixel-by-pixel. */
    uint16_t ns  = (uint16_t) ~src;
    uint16_t np  = (uint16_t) ~pat;
    uint16_t nd  = (uint16_t) ~dst;
    uint16_t out = 0;

    if (truth & 0x01)
        out |= (uint16_t) (ns & nd & np); /* 000 */
    if (truth & 0x02)
        out |= (uint16_t) (ns & nd & pat); /* 001 */
    if (truth & 0x04)
        out |= (uint16_t) (ns & dst & np); /* 010 */
    if (truth & 0x08)
        out |= (uint16_t) (ns & dst & pat); /*011 */
    if (truth & 0x10)
        out |= (uint16_t) (src & nd & np); /* 100 */
    if (truth & 0x20)
        out |= (uint16_t) (src & nd & pat); /*101 */
    if (truth & 0x40)
        out |= (uint16_t) (src & dst & np); /*110 */
    if (truth & 0x80)
        out |= (uint16_t) (src & dst & pat); /*111 */
    return out;
}

static uint16_t
egc_shift(pc98_egc_t *e, unsigned plane, uint16_t val)
{
    unsigned src_off = e->regs[6] & 0x0f;
    unsigned dst_off = (e->regs[6] >> 4) & 0x0f;
    uint16_t out;

    if (src_off == dst_off) {
        out                = (uint16_t) (val | e->leftover[plane]);
        e->leftover[plane] = 0;
        return out;
    }

    if (e->regs[6] & 0x1000) { /* descending/rightward stream */
        if (dst_off > src_off) {
            unsigned n         = dst_off - src_off;
            out                = (uint16_t) ((val >> n) | e->leftover[plane]);
            e->leftover[plane] = (uint16_t) (val << (16 - n));
        } else {
            unsigned n         = src_off - dst_off;
            out                = (uint16_t) ((val >> (16 - n)) | e->leftover[plane]);
            e->leftover[plane] = (uint16_t) (val << n);
        }
    } else { /* ascending/leftward stream */
        if (dst_off > src_off) {
            unsigned n         = dst_off - src_off;
            out                = (uint16_t) ((val << n) | e->leftover[plane]);
            e->leftover[plane] = (uint16_t) (val >> (16 - n));
        } else {
            unsigned n         = src_off - dst_off;
            out                = (uint16_t) ((val << (16 - n)) | e->leftover[plane]);
            e->leftover[plane] = (uint16_t) (val >> n);
        }
    }
    return out;
}

static void
egc_restart(pc98_egc_t *e)
{
    e->count  = (int32_t) (e->regs[7] & 0x0fff) + 1;
    e->first  = 1;
    e->start  = 0;
    e->loaded = 0;
}

void
pc98_egc_reset(pc98_egc_t *e)
{
    memset(e, 0, sizeof(*e));
    e->regs[0] = 0xfff0; /* access */
    e->regs[1] = 0x00ff; /* fg/bg mode */
    e->regs[4] = 0xffff; /* logical mask register */
    e->regs[7] = 0x000f; /* 16 bits */
    e->mask    = 0xffff;
    egc_restart(e);
}

void
pc98_egc_reg_write(pc98_video_t *v, unsigned reg, uint16_t data, uint16_t mem_mask)
{
    pc98_egc_t *e = &v->egc;
    reg &= 7;

    /* VX registers are decoded only in active extended mode. The 6Ah
     * register-write unlock controls mode changes, not these data ports. */
    if (!v->egc_enabled || !(v->grcg.mode & 0x80))
        return;

    /* The mask and color ports have opposite write gates. See NEC VX
     * supplement p.43 and the TSG EGC hardware notes pp.23-25. */
    if (reg == 4 && (e->regs[1] & 0x6000))
        return;
    if ((reg == 3 || reg == 5) && !(e->regs[1] & 0x6000))
        return;

    e->regs[reg] = (uint16_t) ((e->regs[reg] & ~mem_mask) | (data & mem_mask));

    switch (reg) {
        case 3:
        case 5:
            for (unsigned i = 0; i < 4; i++) {
                uint16_t color = (e->regs[reg] & (1u << i)) ? 0xffff : 0;
                if (reg == 3) {
                    e->fg[i]        = color;
                    v->grcg.tile[i] = (uint8_t) color;
                } else {
                    e->bg[i] = color;
                }
            }
            break;
        case 4:
            e->mask = egc_bus_mask(e->regs[4]);
            break;
        case 6:
        case 7:
            /* Shift/length programming starts a new stream. Changing the ROP
             * does not discard a source already read into the shifter. */
            memset(e->leftover, 0, sizeof(e->leftover));
            egc_restart(e);
            break;
        default:
            break;
    }
}

static void
egc_load_pattern(pc98_egc_t *e, const uint16_t data[4], uint16_t mask,
                 bool write)
{
    unsigned lead = (e->regs[1] >> 8) & 3;
    for (unsigned i = 0; i < 4; i++) {
        /* Lead-plane selection is a read-bus choice. PLOAD_W snapshots the
         * destination bank before the write, even with compare read disabled.
         * EGC v1.3 B06/W10/W11 distinguish this from selected-plane PLOAD_R. */
        if ((e->regs[0] & (1u << i)) || (!write && !(e->regs[2] & 0x2000) && i != lead))
            continue;
        e->pat[i] = (uint16_t) ((e->pat[i] & ~mask) | (data[i] & mask));
    }
}

static uint16_t
egc_read_vram(pc98_video_t *v, unsigned page, uint16_t off, uint16_t mem_mask)
{
    pc98_egc_t *e = &v->egc;
    uint16_t    plane_data[4];

    for (unsigned i = 0; i < 4; i++)
        plane_data[i] = direct_word(v, page, i, off);

    /* Original NEC EGCs return the previous CPU VRAM write in CPU-source
     * mode, rather than performing a VRAM read/compare (TSG notes p.30).
     * In particular, this read must not clock VRAM data into the shifter. */
    if (e->regs[2] & 0x0400)
        return (uint16_t) (e->cpu_data & mem_mask);

    if ((e->regs[2] & 0x0300) == 0x0100) {
        egc_load_pattern(e, plane_data, mem_mask, false);
    }

    if (e->first && !e->start && !e->loaded) {
        unsigned dst_off = (e->regs[6] >> 4) & 0x0f;
        unsigned src_off = e->regs[6] & 0x0f;
        if (dst_off >= src_off)
            e->start = 1;
        e->loaded = 1;
    } else {
        e->start = 1;
    }

    for (unsigned i = 0; i < 4; i++)
        e->src[i] = egc_shift(e, i, plane_data[i]);

    uint16_t ret;
    if (e->regs[2] & 0x2000) {
        /* Compare against the physical foreground latches, independently
         * of the choice of P input. Inhibited planes do not participate. */
        ret = 0xffff;
        for (unsigned i = 0; i < 4; i++) {
            if (!(e->regs[0] & (1u << i)))
                ret &= (uint16_t) ~(e->fg[i] ^ plane_data[i]);
        }
    } else {
        /* Lead-plane readback is the unshifted bus data. The shifted
         * four-plane source is held separately for the next write. */
        ret = plane_data[(e->regs[1] >> 8) & 3];
    }
    return (uint16_t) (ret & mem_mask);
}

static uint16_t
mask_first_bits(uint16_t mask, bool forward, unsigned dst_off)
{
    if (!dst_off)
        return mask;
    if (forward)
        return (uint16_t) (mask & (uint16_t) ~((1u << dst_off) - 1u));
    return (uint16_t) (mask & (uint16_t) ((1u << (16 - dst_off)) - 1u));
}

static uint16_t
end_mask_bits(bool forward, unsigned count)
{
    if (count == 0)
        return 0;
    if (count >= 16)
        return 0xffff;
    if (forward)
        return (uint16_t) ((1u << count) - 1u);
    return (uint16_t) ~((1u << (16 - count)) - 1u);
}

static bool
egc_captures_pattern_without_source(const pc98_egc_t *e)
{
    /* PLOAD_W can capture destination VRAM before the next row is drawn.
     * Without shift input, that write leaves the pixel counter armed. */
    return (e->regs[2] & 0x0700) == 0x0200 && !e->loaded;
}

static void
egc_write_vram(pc98_video_t *v, unsigned page, uint16_t off,
               uint16_t data, uint16_t mem_mask, bool gdc,
               const uint16_t captured[4])
{
    pc98_egc_t *e       = &v->egc;
    uint16_t    mask    = (uint16_t) (e->mask & mem_mask);
    bool        forward = !(e->regs[6] & 0x1000);
    unsigned    dst_off = (e->regs[6] >> 4) & 0x0f;
    unsigned    src_off = e->regs[6] & 0x0f;
    const bool  load_pattern = (e->regs[2] & 0x0300) == 0x0200;
    const bool  cpu_source   = (e->regs[2] & 0x0400) != 0;
    const bool  shift_write  = !gdc && !egc_captures_pattern_without_source(e);

    if (load_pattern) {
        uint16_t before[4];
        for (unsigned i = 0; i < 4; i++)
            before[i] = captured ? captured[i] : direct_word(v, page, i, off);
        egc_load_pattern(e, before, mem_mask, true);
    } else if (!gdc && (e->regs[2] & 0x0700) == 0x0500) {
        /* PS=source and SD=CPU loads the CPU data on a write, including
         * the dummy write which primes a shifted transfer. */
        uint16_t cpu[4] = { data, data, data, data };
        egc_load_pattern(e, cpu, mem_mask, false);
    }

    /* If source starts later than destination, the first host write primes
     * the shifter instead of producing destination bits. */
    if (shift_write && !e->start && src_off > dst_off) {
        if (cpu_source) {
            (void) egc_shift(e, 0, data);
            e->leftover[1] = e->leftover[2] = e->leftover[3] = e->leftover[0];
        }
        e->start = 1;
        return;
    }

    if (shift_write && e->first) {
        mask     = mask_first_bits(mask, forward, dst_off);
        e->start = 1;
    }

    unsigned transfer_bits = (mem_mask == 0xffff) ? 16u : 8u;
    if (shift_write && e->count < (int32_t) transfer_bits) {
        uint16_t endm = end_mask_bits(forward, (unsigned) (e->count > 0 ? e->count : 0));
        if (e->first && dst_off) {
            if (forward)
                endm = (uint16_t) (endm << dst_off);
            else
                endm = (uint16_t) (endm >> dst_off);
        }
        mask &= endm;
    }

    unsigned output_mode = (e->regs[2] >> 11) & 3;
    if (output_mode == 3)
        return; /* reserved */

    /* With PLOAD_R and pattern selected, the ROP uses the shifted source
     * as its pattern input. The unshifted latch is retained for later writes. */
    const bool use_source_pattern = output_mode == 1 && !(e->regs[1] & 0x6000) &&
                                    (e->regs[2] & 0x0300) == 0x0100;

    /* Clock all four shifters, including inhibited write planes. The access
     * mask controls the final stores, not the state of the source stream. */
    if (!gdc && cpu_source) {
        for (unsigned i = 0; i < 4; i++)
            e->src[i] = egc_shift(e, i, data);
    }

    for (unsigned i = 0; i < 4; i++) {
        if (e->regs[0] & (1u << i))
            continue; /* 1 = plane inhibited */

        uint16_t dst = captured ? captured[i] : direct_word(v, page, i, off);
        uint16_t src = e->src[i];
        uint16_t pat = color_pattern(v, i);
        uint16_t out;

        if (gdc && cpu_source)
            src = data;

        switch (output_mode) {
            case 0:
                out = data;
                break;
            case 1:
                out = pc98_egc_rop((uint8_t) e->regs[2], src, use_source_pattern ? src : pat, dst);
                break;
            case 2:
                out = pat;
                break;
            default:
                out = dst;
                break;
        }

        direct_word_write(v, page, i, off, out, mask);
    }

    /* Source/destination bit addresses are invalid for GDC accesses
     * (NEC VX supplement p.46). */
    if (!shift_write)
        return;

    int consumed;
    if (mem_mask != 0xffff)
        consumed = e->first ? 8 - (int) (dst_off & 7) : 8;
    else
        consumed = e->first ? 16 - (int) dst_off : 16;
    e->count -= consumed;
    e->first = 0;

    if (e->count <= 0) {
        /* The length setting is retained for the next raster. First/last
         * masks and the dummy-write stage delimit the new line. */
        egc_restart(e);
    }
}

uint16_t
pc98_gvram_read16(pc98_video_t *v, unsigned plane, uint16_t off, uint16_t mem_mask)
{
    uint16_t native_mask = egc_bus_mask(mem_mask);
    uint16_t native;

    if (!(v->grcg.mode & 0x80))
        native = (uint16_t) (direct_word(v, v->cpu_page, plane, off) & native_mask);
    else if (v->egc_enabled)
        native = egc_read_vram(v, v->cpu_page, off, native_mask);
    else if (v->grcg.mode & 0x40)
        native = 0; /* NEC prohibits RMW reads; zero is an emulation policy. */
    else {
        uint16_t mismatch = 0;
        for (unsigned i = 0; i < 4; i++) {
            if (!(v->grcg.mode & (1u << i))) {
                uint16_t tile = (uint16_t) (v->grcg.tile[i] | ((uint16_t) v->grcg.tile[i] << 8));
                mismatch |= (uint16_t) (direct_word(v, v->cpu_page, i, off) ^ tile);
            }
        }
        native = (uint16_t) (~mismatch & native_mask);
    }

    /* The CPU aperture reverses bit numbering within each byte relative to
     * the GDC-native VRAM representation. */
    return (uint16_t) (egc_bus_mask(native) & mem_mask);
}

unsigned
pc98_gvram_access_phases(const pc98_video_t *v, int write)
{
    if (!(v->grcg.mode & 0x80))
        return write ? PC98_VRAM_WRITE : PC98_VRAM_READ;
    if (!v->egc_enabled)
        return write ? ((v->grcg.mode & 0x40) ? PC98_VRAM_READ | PC98_VRAM_WRITE : PC98_VRAM_WRITE) : ((v->grcg.mode & 0x40) ? 0 : PC98_VRAM_READ);
    const pc98_egc_t *e = &v->egc;
    if (!write)
        return e->regs[2] & 0x0400 ? 0 : PC98_VRAM_READ;
    unsigned phases = (e->regs[2] & 0x0300) == 0x0200 ? PC98_VRAM_READ : 0;
    const bool priming = !egc_captures_pattern_without_source(e) && !e->start &&
                         (e->regs[6] & 15) > ((e->regs[6] >> 4) & 15);
    if (priming || ((e->regs[2] >> 11) & 3) == 3)
        return phases; /* Priming/reserved writes do not store in VRAM. */
    return PC98_VRAM_READ | PC98_VRAM_WRITE;
}

void
pc98_gvram_capture(const pc98_video_t *v, uint16_t off, uint16_t before[4])
{
    for (unsigned plane = 0; plane < 4; plane++)
        before[plane] = direct_word(v, v->cpu_page, plane, off);
}

static void
charger_write(pc98_video_t *v, unsigned page, unsigned plane,
              uint16_t off, uint16_t data, uint16_t mem_mask,
              bool gdc, const uint16_t captured[4])
{
    if (!gdc)
        v->egc.cpu_data = (uint16_t) (data & mem_mask);

    if (!(v->grcg.mode & 0x80)) {
        direct_word_write(v, page, plane, off, data, mem_mask);
        return;
    }

    if (v->egc_enabled) {
        egc_write_vram(v, page, off, data, mem_mask, gdc, captured);
        return;
    }

    /* GRCG RMW uses the same mask latch as extended EGC mode. A byte
     * access clears the other lane rather than merging its previous mask.
     * TSG hardware experiments, pp.28-29. */
    if (v->grcg.mode & 0x40) {
        v->egc.mask    = (uint16_t) (data & mem_mask);
        v->egc.regs[4] = egc_bus_mask(v->egc.mask);
    }

    for (unsigned i = 0; i < 4; i++) {
        if (v->grcg.mode & (1u << i))
            continue;
        uint16_t tile = (uint16_t) (v->grcg.tile[i] | ((uint16_t) v->grcg.tile[i] << 8));
        if (v->grcg.mode & 0x40) {
            uint16_t old       = captured ? captured[i] : direct_word(v, page, i, off);
            uint16_t effective = (uint16_t) (data & mem_mask);
            uint16_t out       = (uint16_t) ((old & ~effective) | (tile & effective));
            direct_word_write(v, page, i, off, out, mem_mask);
        } else {
            direct_word_write(v, page, i, off, tile, mem_mask);
        }
    }
}

void
pc98_gvram_write16(pc98_video_t *v, unsigned plane, uint16_t off,
                   uint16_t data, uint16_t mem_mask)
{
    /* The GDC and CPU see different bit numbering, but share the drawing
     * bank, charger and its latches. */
    charger_write(v, v->cpu_page, plane, off, egc_bus_mask(data),
                  egc_bus_mask(mem_mask), false, NULL);
}

void
pc98_gvram_write16_latched(pc98_video_t *v, unsigned plane, uint16_t off,
                           uint16_t data, uint16_t mem_mask,
                           const uint16_t before[4])
{
    charger_write(v, v->cpu_page, plane, off, egc_bus_mask(data),
                  egc_bus_mask(mem_mask), false, before);
}

uint8_t
pc98_gvram_read8(pc98_video_t *v, unsigned plane, uint16_t byte_off)
{
    uint16_t off  = (uint16_t) (byte_off >> 1);
    uint16_t mask = (byte_off & 1) ? 0xff00 : 0x00ff;
    uint16_t w    = pc98_gvram_read16(v, plane, off, mask);
    return (byte_off & 1) ? (uint8_t) (w >> 8) : (uint8_t) w;
}

void
pc98_gvram_write8(pc98_video_t *v, unsigned plane, uint16_t byte_off, uint8_t data)
{
    uint16_t off = (uint16_t) (byte_off >> 1);
    if (byte_off & 1)
        pc98_gvram_write16(v, plane, off, (uint16_t) data << 8, 0xff00);
    else
        pc98_gvram_write16(v, plane, off, data, 0x00ff);
}

void
pc98_grcg_tile_write(pc98_video_t *v, uint8_t data)
{
    unsigned i      = v->grcg.tile_index & 3;
    uint8_t  tile   = bitrev8(data);
    v->grcg.tile[i] = tile;
    v->egc.fg[i]    = (uint16_t) (tile | ((uint16_t) tile << 8));
    v->grcg.tile_index = (uint8_t) ((v->grcg.tile_index + 1) & 3);
}
