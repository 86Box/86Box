/*
 * NEC PC-9801 graphics front end: dual uPD7220, GRCG, EGC, planar VRAM and
 * character-generator window.
 *
 * On the VX the EGC sits between both bus masters (CPU and graphics GDC)
 * and planar VRAM. Its compatibility mode supplies the GRCG functions.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pic.h>
#include <86box/rom.h>
#include <86box/pc98_log.h>
#include <86box/pc98_rom.h>
#include <86box/pc98_bios_patch.h>
#include <86box/timer.h>
#include <86box/vid_pc98.h>
#include <86box/video.h>
#include <86box/ui.h>

static uint16_t
tvram_gdc_read(void *opaque, uint32_t addr)
{
    pc98_video_t *v = (pc98_video_t *) opaque;
    return v->tvram[addr & 0x1fff];
}

static void
tvram_gdc_write(void *opaque, uint32_t addr, uint16_t data)
{
    pc98_video_t *v         = (pc98_video_t *) opaque;
    v->tvram[addr & 0x1fff] = data;
}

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

static uint16_t
gvram_gdc_read(void *opaque, uint32_t addr)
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

static void
gvram_gdc_write(void *opaque, uint32_t addr, uint16_t data)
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

static void
egc_reset(pc98_egc_t *e)
{
    memset(e, 0, sizeof(*e));
    e->regs[0] = 0xfff0; /* access */
    e->regs[1] = 0x00ff; /* fg/bg mode */
    e->regs[4] = 0xffff; /* logical mask register */
    e->regs[7] = 0x000f; /* 16 bits */
    e->mask    = 0xffff;
    egc_restart(e);
}

static void
egc_reg_write(pc98_video_t *v, unsigned reg, uint16_t data, uint16_t mem_mask)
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

void
pc98_video_init(pc98_video_t *v)
{
    memset(v, 0, sizeof(*v));
    /* PC-98 memory switches are battery-backed firmware settings exposed in
     * the tail of TVRAM.  Use the documented NEC defaults rather than an
     * all-ones power-on image; the IPL reads these very early during POST. */
    {
        static const uint8_t defaults[16] = {
            0xe1, 0x48, 0xe1, 0x05, 0xe1, 0x04, 0xe1, 0x00,
            0xe1, 0x01, 0xe1, 0x00, 0xe1, 0x00, 0xe1, 0x00
        };
        memcpy(v->memsw, defaults, sizeof(defaults));
    }
    upd7220_init(&v->text_gdc, v, tvram_gdc_read, tvram_gdc_write);
    upd7220_init(&v->graph_gdc, v, gvram_gdc_read, gvram_gdc_write);
    pc98_video_reset(v);
}

void
pc98_video_reset(pc98_video_t *v)
{
    memset(v->gvram, 0, sizeof(v->gvram));
    memset(v->tvram, 0, sizeof(v->tvram));
    memset(v->ext_gvram, 0, sizeof(v->ext_gvram));
    memset(&v->grcg, 0, sizeof(v->grcg));
    egc_reset(&v->egc);
    v->egc_enabled = 0;
    v->cpu_page = v->display_page = 0;
    v->font_addr                  = 0;
    v->font_line                  = 0;
    v->font_lr                    = 0;
    v->kac                        = 0;
    memset(v->palette, 0, sizeof(v->palette));
    v->palette_index = 0;
    memset(v->analog_palette, 0, sizeof(v->analog_palette));
    v->pegc_palette_index  = 0;
    v->pegc_palette_active = false;
    v->pegc_packed_mode    = true;
    v->pegc_linear_enabled = false;
    memset(v->pegc_palette, 0, sizeof(v->pegc_palette));
    memset(v->pegc_bank, 0, sizeof(v->pegc_bank));
    memset(v->pegc_regs, 0, sizeof(v->pegc_regs));
    memset(v->pegc_pattern, 0, sizeof(v->pegc_pattern));
    v->pegc_pattern_mask = 31;
    v->pegc_remain       = 0;
    v->pegc_first_r      = true;
    v->pegc_first_w      = true;
    v->pegc_shift_cnt    = 0;
    v->pegc_latch_width  = 0;
    memset(v->pegc_shift_buf, 0, sizeof(v->pegc_shift_buf));
    v->ext2_ff           = 0;
    v->display_freq      = 0;
    memset(v->txt_scroll, 0, sizeof(v->txt_scroll));
    memset(v->video_ff, 0, sizeof(v->video_ff));
    memset(v->ex_video_ff, 0, sizeof(v->ex_video_ff));
    v->ex_video_ff[0x41] = v->ex_video_ff[0x42] = v->graph_clock_fast ? 1u : 0u;
    v->border_color                             = 0;
    v->mon_freq_6e                              = 1;
    memset(v->ext_attr_ff, 0, sizeof(v->ext_attr_ff));
    v->ext_attr_ff[0x09] = 1;
    v->ruled_line_color  = 0;
    v->dpms_ctrl         = 0;
    upd7220_reset(&v->text_gdc);
    upd7220_reset(&v->graph_gdc);
}

void
pc98_video_destroy(pc98_video_t *v)
{
    if (v->owns_ipl)
        free(v->ipl_rom);
    if (v->owns_font)
        free(v->font_rom);
    v->ipl_rom = v->font_rom = NULL;
    v->ipl_size = v->font_dump_size = 0;
    v->owns_ipl = v->owns_font = 0;
}

static int
read_exact_file(const char *path, uint8_t *dst, size_t expected)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    long size = ftell(f);
    if (size < 0 || (size_t) size != expected) {
        fclose(f);
        return -2;
    }
    rewind(f);
    size_t got = fread(dst, 1, expected, f);
    fclose(f);
    return got == expected ? 0 : -3;
}

int
pc98_video_load_ipl(pc98_video_t *v, const char *path)
{
    uint8_t *buf = (uint8_t *) malloc(PC98_IPL_REGION_SIZE);
    if (!buf)
        return -4;
    int r = read_exact_file(path, buf, PC98_IPL_REGION_SIZE);
    if (r) {
        free(buf);
        return r;
    }
    if (v->owns_ipl)
        free(v->ipl_rom);
    v->ipl_rom  = buf;
    v->ipl_size = PC98_IPL_REGION_SIZE;
    v->owns_ipl = 1;
    return 0;
}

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

int
pc98_video_load_font(pc98_video_t *v, const char *path)
{
    uint8_t *dump = (uint8_t *) malloc(PC98_FONT_DUMP_SIZE);
    if (!dump)
        return -4;

    int r = read_exact_file(path, dump, PC98_FONT_DUMP_SIZE);
    if (!r)
        r = pc98_video_install_font_dump(v, dump, PC98_FONT_DUMP_SIZE);
    free(dump);
    return r;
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
static uint32_t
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
 * For ordinary two-byte Kanji, the CPU byte lane selects the left/right
 * half: even address = one byte, odd address = the other.  The 56xx/57xx
 * programmable-character area is special: A5h bit 5 supplies L/R, so both
 * byte lanes resolve through that latch.  ANK and the 8x16 single-byte area
 * ignore the LR argument in pc98_cg_offset(), so passing the bus lane there
 * is harmless and keeps all address decoding in one place.
 */
static uint32_t
pc98_cg_window_offset(const pc98_video_t *v, uint32_t window_off,
                      int *writable)
{
    const uint16_t hi = (uint16_t) (v->font_addr & 0xff00u);
    const uint32_t lr = (hi == 0x5600u || hi == 0x5700u)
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

static uint8_t
pc98_cg_read(const pc98_video_t *v, uint32_t off)
{
    const uint8_t *backup = pc98_cg_backup_byte(v, off);
    if (backup)
        return *backup;
    return v->font_rom ? v->font_rom[off] : 0xff;
}

static void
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

static void
video_ff_write(pc98_video_t *v, uint8_t data)
{
    unsigned reg = (data & 0x0e) >> 1;
    /* A direct write to the 200-line flip-flop can override the BIOS mode. */
    v->video_ff[reg] = data & 1;
    v->kac = v->video_ff[5];
}

static void
ex_video_ff_write(pc98_video_t *v, uint8_t data)
{
    /* The Ap2 BIOS selects the PEGC before loading its 256-entry DAC.
     * Its writes share A8h-AEh with the two legacy palettes. */
    const unsigned reg = (data & 0xfeu) >> 1;

    /* GDC CLOCK-1 (82h/83h) and CLOCK-2 (84h/85h): 5 MHz requires both
     * set; clearing either switches to 2.5 MHz on normal-resolution models. */
    if ((reg == 0x41u) || (reg == 0x42u)) {
        v->ex_video_ff[reg] = data & 1u;
        v->graph_clock_fast = (v->ex_video_ff[0x41] && v->ex_video_ff[0x42]) ? 1u : 0u;
        return;
    }

    if (v->has_pegc) {
        if ((reg == 2u) && !v->ex_video_ff[3])
            return;
        v->ex_video_ff[reg]    = data & 1u;
        v->egc_enabled         = (v->ex_video_ff[2] != 0);
        v->pegc_palette_active = (v->ex_video_ff[0x10] != 0);
        return;
    } else {
        if ((data & 0xf0) != 0)
            return;

        if ((reg == 2) && !v->ex_video_ff[3])
            return;
        if (reg < 4)
            v->ex_video_ff[reg] = data & 1;

        v->egc_enabled = v->ex_video_ff[2];
    }
}

static uint8_t *
pc98_palette_register(pc98_video_t *v, unsigned reg)
{
    static const unsigned component[] = { 1, 0, 2 }; /* G, R, B */

    if (v->pegc_palette_active)
        return reg ? &v->pegc_palette[v->pegc_palette_index][component[reg - 1]]
                   : &v->pegc_palette_index;
    if (v->ex_video_ff[0])
        return reg ? &v->analog_palette[v->palette_index][component[reg - 1]]
                   : &v->palette_index;
    return &v->palette[reg];
}


uint8_t
pc98_video_in8(pc98_video_t *v, uint16_t port)
{
    switch (port) {
        case 0x0060:
            return upd7220_read(&v->text_gdc, 0);
        case 0x0062:
            return upd7220_read(&v->text_gdc, 1);
        case 0x0068:
            if (!v->has_pegc)
                return 0xffu;
            return (uint8_t) ((v->video_ff[5] ? 0x80u : 0u) |
                              (v->video_ff[4] ? 0x40u : 0u) |
                              (v->video_ff[2] ? 0x08u : 0u) |
                              (v->video_ff[1] ? 0x04u : 0u) |
                              (v->video_ff[0] ? 0x01u : 0u));
        case 0x006a:
            if (!v->has_pegc)
                return 0xffu;
            return (uint8_t) ((v->ext_attr_ff[0x0f] ? 0x10u : 0u) |
                              (v->ext_attr_ff[0x01] ? 0x00u : 0x01u));
        case 0x006c:
            return v->has_pegc ? v->border_color : 0xffu;
        case 0x006e:
            if (!v->has_pegc)
                return 0xffu;
            return (uint8_t) ((v->ext_attr_ff[0x0b] ? 0x80u : 0u) |
                              (v->ext_attr_ff[0x09] ? 0x00u : 0x10u) |
                              (v->ext_attr_ff[0x01] ? 0x01u : 0u));
        case 0x0070:
            return v->txt_scroll[0];
        case 0x0072:
            return v->txt_scroll[1];
        case 0x0074:
            return v->txt_scroll[2];
        case 0x0076:
            return v->txt_scroll[3];
        case 0x0078:
            return v->txt_scroll[4];
        case 0x007a:
            return v->txt_scroll[5];
        case 0x00a0:
            return upd7220_read(&v->graph_gdc, 0);
        case 0x00a2:
            return upd7220_read(&v->graph_gdc, 1);
        case 0x00a4:
            return v->display_page & 1;
        case 0x00a6:
            return v->cpu_page & 1;
        case 0x00a7:
            return v->has_pegc ? v->ruled_line_color : 0xffu;
        case 0x00a8:
        case 0x00aa:
        case 0x00ac:
        case 0x00ae:
            return *pc98_palette_register(v, (port - 0x00a8u) >> 1);
        case 0x00a9:
            return pc98_cg_read(v, pc98_font_window_offset(v));
        case 0x09a2:
            return v->has_pegc ? (v->dpms_ctrl & 0xc0u) : 0xffu;
        default:
            /* VX EGC ports are write-only. Readback exists on later H98/GS
             * hardware, not on the machine this device emulates. */
            return 0xff;
    }
}

void
pc98_video_out8(pc98_video_t *v, uint16_t port, uint8_t data)
{
    switch (port) {
        case 0x0060:
            upd7220_write(&v->text_gdc, 0, data);
            return;
        case 0x0062:
            upd7220_write(&v->text_gdc, 1, data);
            return;
        case 0x0068:
            video_ff_write(v, data);
            return;
        case 0x006a:
            ex_video_ff_write(v, data);
            return;
        case 0x006c:
            v->border_color = data;
            return;
        case 0x006e:
            if (v->has_pegc) {
                const unsigned reg = (data >> 1) & 0x1fu;
                if ((reg == 0x01u) || v->ext_attr_ff[0x01])
                    v->ext_attr_ff[reg] = data & 1u;
            } else {
                v->mon_freq_6e = data & 1u;
            }
            return;
        case 0x0070:
            v->txt_scroll[0] = data;
            return;
        case 0x0072:
            v->txt_scroll[1] = data;
            return;
        case 0x0074:
            v->txt_scroll[2] = data;
            return;
        case 0x0076:
            v->txt_scroll[3] = data;
            return;
        case 0x0078:
            v->txt_scroll[4] = data;
            return;
        case 0x007a:
            v->txt_scroll[5] = data;
            return;
        case 0x007c:
            v->grcg.mode       = data;
            v->grcg.tile_index = 0;
            return;
        case 0x007e:
            {
                unsigned i      = v->grcg.tile_index & 3;
                uint8_t  tile   = bitrev8(data);
                v->grcg.tile[i] = tile;
                v->egc.fg[i]    = (uint16_t) (tile | ((uint16_t) tile << 8));
            }
            v->grcg.tile_index = (uint8_t) ((v->grcg.tile_index + 1) & 3);
            return;
        case 0x00a0:
            upd7220_write(&v->graph_gdc, 0, data);
            return;
        case 0x00a2:
            upd7220_write(&v->graph_gdc, 1, data);
            return;
        /* NEC CG code latch: A1h is the low JIS byte, A3h is the normalized
         * high byte (JIS high - 20h).  The VX BIOS writes A3h first and A1h
         * second after normalising the JIS code. */
        case 0x00a1:
            v->font_addr = (uint16_t) ((v->font_addr & 0xff00) | data);
            return;
        case 0x00a3:
            v->font_addr = (uint16_t) ((v->font_addr & 0x00ff) | ((uint16_t) data << 8));
            return;
        case 0x00a5:
            v->font_line = (uint8_t) ((data & 0x0f) << 1);
            v->font_lr   = (uint8_t) (((data >> 5) & 1) ^ 1);
            return;
        case 0x00a4:
            v->display_page = data & 1;
            return;
        case 0x00a6:
            v->cpu_page = data & 1;
            return;
        case 0x00a7:
            if (v->has_pegc)
                v->ruled_line_color = data;
            return;
        case 0x00a8:
        case 0x00aa:
        case 0x00ac:
        case 0x00ae:
            if (!v->pegc_palette_active && v->ex_video_ff[0])
                data &= 0x0f;
            *pc98_palette_register(v, (port - 0x00a8u) >> 1) = data;
            return;
        case 0x00a9: {
            int writable;
            const uint32_t off = pc98_cg_offset(v, v->font_line, v->font_lr, &writable);
            pc98_cg_write(v, off, writable, data);
            return;
        }
        case 0x09a2:
            if (v->has_pegc)
                v->dpms_ctrl = data & 0xc0u;
            return;
        default:
            if (port >= 0x04a0 && port <= 0x04af) {
                /* Tolerate byte programming for existing guests. Real VX EGC
                 * software must use even-port word OUTs; this fallback does not
                 * emulate the bus hang from unsupported accesses. */
                unsigned reg  = (port - 0x04a0) >> 1;
                uint16_t mask = (port & 1) ? 0xff00 : 0x00ff;
                uint16_t word = (port & 1) ? (uint16_t) data << 8 : data;
                egc_reg_write(v, reg, word, mask);
            }
            return;
    }
}

uint16_t
pc98_video_in16(pc98_video_t *v, uint16_t port)
{
    return (uint16_t) (pc98_video_in8(v, port) | ((uint16_t) pc98_video_in8(v, (uint16_t) (port + 1)) << 8));
}

void
pc98_video_out16(pc98_video_t *v, uint16_t port, uint16_t data)
{
    if (port >= 0x04a0 && port <= 0x04ae && !(port & 1)) {
        egc_reg_write(v, (port - 0x04a0) >> 1, data, 0xffff);
        return;
    }
    pc98_video_out8(v, port, (uint8_t) data);
    pc98_video_out8(v, (uint16_t) (port + 1), (uint8_t) (data >> 8));
}

uint8_t
pc98_video_ext2_ff_in(const pc98_video_t *v)
{
    uint8_t res = 0;

    switch (v->ext2_ff) {
        case 0x01: res = v->video_ff[1]; break;
        case 0x02: res = v->video_ff[4]; break;
        case 0x03: res = v->video_ff[7]; break;
        case 0x04: res = v->ex_video_ff[0x00]; break;
        case 0x05: res = v->ex_video_ff[0x20]; break;
        case 0x06: res = v->ex_video_ff[0x22]; break;
        case 0x07: res = v->ex_video_ff[0x02]; break;
        case 0x08: res = v->ex_video_ff[0x03]; break;
        case 0x09: res = v->ex_video_ff[0x41]; break;
        case 0x0a: res = v->ex_video_ff[0x10]; break;
        case 0x0b: res = v->ex_video_ff[0x31]; break;
        case 0x0d: res = v->ex_video_ff[0x34]; break;
        case 0x0e: res = v->ex_video_ff[0x11]; break;
        case 0x0f: res = v->ex_video_ff[0x12]; break;
        case 0x10: res = v->ex_video_ff[0x35]; break;
        case 0x11: res = v->ex_video_ff[0x13]; break;
        case 0x12: res = v->ex_video_ff[0x16]; break;
        case 0x13: res = v->ex_video_ff[0x14]; break;
        case 0x14: res = v->ex_video_ff[0x33]; break;
        case 0x15: res = v->ex_video_ff[0x30]; break;
        case 0x17: res = v->ex_video_ff[0x36]; break;
        case 0x18: res = v->ex_video_ff[0x15]; break;
        default:   res = 0; break;
    }

    return (uint8_t) ((res & 1u) | (v->graph_clock_fast ? 0x02u : 0x00u));
}

void
pc98_video_ext2_ff_out(pc98_video_t *v, uint8_t data)
{
    v->ext2_ff = data;
}

static uint32_t
pegc_pattern_read_bits(const pc98_video_t *v, unsigned slot, unsigned lane_bit, unsigned bit_count)
{
    const uint16_t rop = (uint16_t) (v->pegc_regs[0x08] | ((uint16_t) v->pegc_regs[0x09] << 8));
    if (rop & 0x8000u) {
        if (slot >= 32u || lane_bit != 0u)
            return 0u;
        return v->pegc_pattern[slot];
    }
    if (slot >= 8u)
        return 0u;
    uint32_t ret = 0u;
    for (unsigned i = 0; i < bit_count && (lane_bit + i) < 32u; i++) {
        if (v->pegc_pattern[lane_bit + i] & (1u << slot))
            ret |= (1u << i);
    }
    return ret;
}

static void
pegc_pattern_write_bits(pc98_video_t *v, unsigned slot, unsigned lane_bit, unsigned bit_count, uint32_t data)
{
    const uint16_t rop = (uint16_t) (v->pegc_regs[0x08] | ((uint16_t) v->pegc_regs[0x09] << 8));
    if (rop & 0x8000u) {
        if (slot < 32u && lane_bit == 0u)
            v->pegc_pattern[slot] = (uint8_t) data;
        return;
    }
    v->pegc_pattern_mask = (bit_count == 32u) ? 31u : 15u;
    if (slot >= 8u)
        return;
    const uint8_t pbit = (uint8_t) (1u << slot);
    for (unsigned i = 0; i < bit_count && (lane_bit + i) < 32u; i++) {
        if (data & (1u << i))
            v->pegc_pattern[lane_bit + i] |= pbit;
        else
            v->pegc_pattern[lane_bit + i] &= (uint8_t) ~pbit;
    }
}

uint8_t
pc98_pegc_mmio_read8(pc98_video_t *v, uint32_t off)
{
    off &= 0x7fffu;
    if (off == 0x0004u)
        return v->pegc_bank[0] & 0x0fu;
    if (off == 0x0006u)
        return v->pegc_bank[1] & 0x0fu;
    if (off == 0x0100u)
        return v->pegc_packed_mode ? 0x00u : 0x01u;
    if (off == 0x0102u)
        return v->pegc_linear_enabled ? 0x01u : 0x00u;
    if (off >= 0x0104u && off <= 0x011fu)
        return v->pegc_regs[off - 0x0100u];
    if (off >= 0x0120u && off <= 0x019fu) {
        const unsigned rel = off - 0x0120u;
        return (uint8_t) pegc_pattern_read_bits(v, rel >> 2, (rel & 3u) * 8u, 8u);
    }
    return 0x00u;
}

uint16_t
pc98_pegc_mmio_read16(pc98_video_t *v, uint32_t off)
{
    off &= 0x7fffu;
    if ((off >= 0x0120u && off <= 0x019eu) && !(off & 1u)) {
        const unsigned rel = off - 0x0120u;
        return (uint16_t) pegc_pattern_read_bits(v, rel >> 2, (rel & 3u) * 8u, 16u);
    }
    return (uint16_t) (pc98_pegc_mmio_read8(v, off) |
                       ((uint16_t) pc98_pegc_mmio_read8(v, off + 1u) << 8));
}

uint32_t
pc98_pegc_mmio_read32(pc98_video_t *v, uint32_t off)
{
    off &= 0x7fffu;
    if ((off >= 0x0120u && off <= 0x019cu) && !(off & 3u)) {
        const unsigned rel = off - 0x0120u;
        return pegc_pattern_read_bits(v, rel >> 2, 0u, 32u);
    }
    return (uint32_t) pc98_pegc_mmio_read16(v, off) |
           ((uint32_t) pc98_pegc_mmio_read16(v, off + 2u) << 16);
}

void
pc98_pegc_mmio_write8(pc98_video_t *v, uint32_t off, uint8_t val)
{
    off &= 0x7fffu;
    if (off == 0x0004u) {
        v->pegc_bank[0] = val & 0x0fu;
    } else if (off == 0x0006u) {
        v->pegc_bank[1] = val & 0x0fu;
    } else if (off == 0x0100u) {
        v->pegc_packed_mode = !(val & 0x01u);
        v->pegc_remain      = 0;
        v->pegc_shift_cnt   = 0;
        v->pegc_first_r     = true;
        v->pegc_first_w     = true;
    } else if (off == 0x0102u) {
        v->pegc_linear_enabled = (val & 0x01u) != 0;
    } else if (off >= 0x0104u && off <= 0x011fu) {
        v->pegc_regs[off - 0x0100u] = val;
    } else if (off >= 0x0120u && off <= 0x019fu) {
        const unsigned rel = off - 0x0120u;
        pegc_pattern_write_bits(v, rel >> 2, (rel & 3u) * 8u, 8u, val);
    }
}

void
pc98_pegc_mmio_write16(pc98_video_t *v, uint32_t off, uint16_t val)
{
    off &= 0x7fffu;
    if ((off >= 0x0120u && off <= 0x019eu) && !(off & 1u)) {
        const unsigned rel = off - 0x0120u;
        pegc_pattern_write_bits(v, rel >> 2, (rel & 3u) * 8u, 16u, val);
        return;
    }
    pc98_pegc_mmio_write8(v, off, (uint8_t) val);
    pc98_pegc_mmio_write8(v, off + 1u, (uint8_t) (val >> 8));
}

void
pc98_pegc_mmio_write32(pc98_video_t *v, uint32_t off, uint32_t val)
{
    off &= 0x7fffu;
    if ((off >= 0x0120u && off <= 0x019cu) && !(off & 3u)) {
        const unsigned rel = off - 0x0120u;
        pegc_pattern_write_bits(v, rel >> 2, 0u, 32u, val);
        return;
    }
    pc98_pegc_mmio_write16(v, off, (uint16_t) val);
    pc98_pegc_mmio_write16(v, off + 2u, (uint16_t) (val >> 16));
}

/* E0112h/E0113h expose the fifth shift bit only on a 32-bit VRAM cycle. */
static uint32_t
pegc_planar_read(pc98_video_t *v, uint32_t addr, unsigned width)
{
    uint32_t       ret        = 0;
    const uint8_t  plane_mask = v->pegc_regs[0x04];
    const uint8_t  pal1       = v->pegc_regs[0x14];
    const uint16_t rop        = (uint16_t) (v->pegc_regs[0x08] | ((uint16_t) v->pegc_regs[0x09] << 8));
    const bool     cpu_data   = (rop & 0x0100u) != 0;
    const bool     shift_dir  = (rop & 0x0200u) != 0;
    const bool     pat_update = (rop & 0x2000u) != 0;

    if (pat_update)
        v->pegc_pattern_mask = width - 1u;

    for (unsigned i = 0; i < width; i++) {
        const uint32_t tmp        = (addr + (shift_dir ? width - 1u - i : i)) & 0x7ffffu;
        const uint8_t  pixel_data = v->ext_gvram[tmp];

        if (!((pixel_data ^ pal1) & (uint8_t) ~plane_mask))
            ret |= UINT32_C(1) << i;

        if (pat_update)
            v->pegc_pattern[tmp & v->pegc_pattern_mask] = pixel_data;
    }

    if (!cpu_data) {
        v->pegc_latch_width = 0;
        if (v->pegc_remain == 0u) {
            v->pegc_remain  = (uint16_t) (((v->pegc_regs[0x10] | ((uint16_t) v->pegc_regs[0x11] << 8)) & 0x0fffu) + 1u);
            v->pegc_first_w = true;
            v->pegc_first_r = true;
            v->pegc_shift_cnt = 0;
        }
        const unsigned src_shift  = v->pegc_first_r ? (v->pegc_regs[0x12] & (width - 1u)) : 0u;
        const unsigned read_count = width - src_shift;
        for (unsigned i = 0; i < read_count; i++) {
            const unsigned pos = src_shift + i;
            const uint32_t tmp = (addr + (shift_dir ? width - 1u - pos : pos)) & 0x7ffffu;
            if (v->pegc_shift_cnt < sizeof(v->pegc_shift_buf))
                v->pegc_shift_buf[v->pegc_shift_cnt++] = v->ext_gvram[tmp];
        }
        v->pegc_first_r = false;
    }

    return ret;
}

static void
pegc_planar_write(pc98_video_t *v, uint32_t addr, uint32_t data, unsigned width)
{
    const uint8_t  plane_mask = v->pegc_regs[0x04];
    const uint16_t rop        = (uint16_t) (v->pegc_regs[0x08] | ((uint16_t) v->pegc_regs[0x09] << 8));
    const uint32_t pixel_mask = (uint32_t) v->pegc_regs[0x0c] |
                                ((uint32_t) v->pegc_regs[0x0d] << 8) |
                                ((uint32_t) v->pegc_regs[0x0e] << 16) |
                                ((uint32_t) v->pegc_regs[0x0f] << 24);
    const bool     cpu_data    = (rop & 0x0100u) != 0;
    const bool     shift_dir   = (rop & 0x0200u) != 0;
    const uint8_t  ropmethod   = (uint8_t) ((rop >> 10) & 3u);
    const bool     ropupdmode  = (rop & 0x1000u) != 0;
    const uint8_t  pal1        = v->pegc_regs[0x14];
    const uint8_t  pal2        = v->pegc_regs[0x18];

    if (v->pegc_remain == 0u) {
        v->pegc_remain    = (uint16_t) (((v->pegc_regs[0x10] | ((uint16_t) v->pegc_regs[0x11] << 8)) & 0x0fffu) + 1u);
        v->pegc_first_w   = true;
        v->pegc_first_r   = true;
        v->pegc_shift_cnt = 0;
    }

    const unsigned dst_shift = v->pegc_first_w ? (v->pegc_regs[0x13] & (width - 1u)) : 0u;

    if (cpu_data) {
        const unsigned src_shift = v->pegc_first_r ? (v->pegc_regs[0x12] & (width - 1u)) : 0u;
        v->pegc_latch_width = 0;
        for (unsigned i = src_shift; i < width; i++) {
            const unsigned bit_idx = i ^ 7u; /* Pixels run from MSB to LSB within a byte. */
            if (v->pegc_shift_cnt < sizeof(v->pegc_shift_buf))
                v->pegc_shift_buf[v->pegc_shift_cnt++] = (data & (UINT32_C(1) << bit_idx)) ? 0xffu : 0x00u;
        }
        v->pegc_first_r = false;
    }

    unsigned process_count = width - dst_shift;
    if (process_count > v->pegc_remain)
        process_count = v->pegc_remain;
    /* An underfilled shifter must not consume pixels or advance the destination. */
    if (process_count > v->pegc_shift_cnt) {
        if (v->pegc_latch_width != width || v->pegc_remain != width ||
            dst_shift || (v->pegc_regs[0x12] & (width - 1u)))
            return;
        v->pegc_shift_cnt = (uint8_t) width;
    }

    for (unsigned i = 0; i < process_count; i++) {
        const unsigned p_idx          = i + dst_shift;
        const uint32_t tmp            = (addr + (shift_dir ? width - 1u - p_idx : p_idx)) & 0x7ffffu;
        const uint32_t pixel_mask_pos = UINT32_C(1) << (p_idx ^ 7u);

        if (pixel_mask & pixel_mask_pos) {
            const uint8_t src = v->pegc_shift_buf[i];
            const uint8_t dst = v->ext_gvram[tmp];

            if (ropupdmode) {
                uint8_t c4 = 0, c8 = 0, res = 0;
                if (ropmethod == 0u) {
                    c4 = c8 = v->pegc_pattern[tmp & v->pegc_pattern_mask];
                } else if (ropmethod == 1u) {
                    c4 = c8 = pal2;
                } else if (ropmethod == 2u) {
                    c4 = c8 = pal1;
                } else {
                    c4 = pal1;
                    c8 = pal2;
                }
                if (rop & 0x80u) res |= (uint8_t) (src & dst & c4);
                if (rop & 0x40u) res |= (uint8_t) (src & dst & (uint8_t) ~c4);
                if (rop & 0x20u) res |= (uint8_t) (src & (uint8_t) ~dst & c4);
                if (rop & 0x10u) res |= (uint8_t) (src & (uint8_t) ~dst & (uint8_t) ~c4);
                if (rop & 0x08u) res |= (uint8_t) ((uint8_t) ~src & dst & c8);
                if (rop & 0x04u) res |= (uint8_t) ((uint8_t) ~src & dst & (uint8_t) ~c8);
                if (rop & 0x02u) res |= (uint8_t) ((uint8_t) ~src & (uint8_t) ~dst & c8);
                if (rop & 0x01u) res |= (uint8_t) ((uint8_t) ~src & (uint8_t) ~dst & (uint8_t) ~c8);

                v->ext_gvram[tmp] = (uint8_t) ((dst & plane_mask) | (res & (uint8_t) ~plane_mask));
            } else {
                v->ext_gvram[tmp] = (uint8_t) ((src & (uint8_t) ~plane_mask) | (dst & plane_mask));
            }
        }
        v->pegc_remain--;
    }

    if (v->pegc_remain == 0u) {
        v->pegc_latch_width = (process_count == width && v->pegc_shift_cnt == width) ? (uint8_t) width : 0;
        v->pegc_first_w     = true;
        v->pegc_first_r     = true;
        v->pegc_shift_cnt   = 0;
    } else {
        v->pegc_first_w = false;
        const unsigned rem = v->pegc_shift_cnt - process_count;
        for (unsigned i = 0; i < rem; i++)
            v->pegc_shift_buf[i] = v->pegc_shift_buf[i + process_count];
        v->pegc_shift_cnt = (uint8_t) rem;
    }
}

uint8_t
pc98_pegc_vram_read8(pc98_video_t *v, uint32_t off)
{
    const uint32_t bank_idx = off >> 15;
    if (bank_idx > 1u)
        return 0xffu;
    if (v->pegc_packed_mode) {
        const uint32_t addr = (((uint32_t) (v->pegc_bank[bank_idx] & 0x0fu) << 15) | (off & 0x7fffu)) & 0x7ffffu;
        return v->ext_gvram[addr];
    }
    const uint16_t w = (uint16_t) pegc_planar_read(v, (off & ~1u) * 8u, 16u);
    return (off & 1u) ? (uint8_t) (w >> 8) : (uint8_t) w;
}

uint16_t
pc98_pegc_vram_read16(pc98_video_t *v, uint32_t off)
{
    const uint32_t bank_idx = off >> 15;
    if (bank_idx > 1u)
        return 0xffffu;
    if (v->pegc_packed_mode) {
        if ((off & 0x7fffu) <= 0x7ffeu) {
            const uint32_t addr = (((uint32_t) (v->pegc_bank[bank_idx] & 0x0fu) << 15) | (off & 0x7fffu)) & 0x7ffffu;
            return (uint16_t) (v->ext_gvram[addr] | ((uint16_t) v->ext_gvram[addr + 1u] << 8));
        }
        return (uint16_t) (pc98_pegc_vram_read8(v, off) | ((uint16_t) pc98_pegc_vram_read8(v, off + 1u) << 8));
    }
    if (!(off & 1u))
        return (uint16_t) pegc_planar_read(v, off * 8u, 16u);
    const uint8_t lo = pc98_pegc_vram_read8(v, off);
    return (uint16_t) (lo | ((uint16_t) pc98_pegc_vram_read8(v, off + 1u) << 8));
}

uint32_t
pc98_pegc_vram_read32(pc98_video_t *v, uint32_t off)
{
    const uint32_t bank_idx = off >> 15;
    if (bank_idx > 1u)
        return 0xffffffffu;
    if (v->pegc_packed_mode && (off & 0x7fffu) <= 0x7ffcu) {
        const uint32_t addr = (((uint32_t) (v->pegc_bank[bank_idx] & 0x0fu) << 15) | (off & 0x7fffu)) & 0x7ffffu;
        return (uint32_t) v->ext_gvram[addr] |
               ((uint32_t) v->ext_gvram[addr + 1u] << 8) |
               ((uint32_t) v->ext_gvram[addr + 2u] << 16) |
               ((uint32_t) v->ext_gvram[addr + 3u] << 24);
    }
    if (!v->pegc_packed_mode && !(off & 3u))
        return pegc_planar_read(v, off * 8u, 32u);
    const uint16_t lo = pc98_pegc_vram_read16(v, off);
    return (uint32_t) lo | ((uint32_t) pc98_pegc_vram_read16(v, off + 2u) << 16);
}

void
pc98_pegc_vram_write8(pc98_video_t *v, uint32_t off, uint8_t val)
{
    const uint32_t bank_idx = off >> 15;
    if (bank_idx > 1u)
        return;
    if (v->pegc_packed_mode) {
        const uint32_t addr = (((uint32_t) (v->pegc_bank[bank_idx] & 0x0fu) << 15) | (off & 0x7fffu)) & 0x7ffffu;
        v->ext_gvram[addr]  = val;
        return;
    }
    pegc_planar_write(v, (off & ~1u) * 8u, (off & 1u) ? ((uint32_t) val << 8) : val, 16u);
}

void
pc98_pegc_vram_write16(pc98_video_t *v, uint32_t off, uint16_t val)
{
    const uint32_t bank_idx = off >> 15;
    if (bank_idx > 1u)
        return;
    if (v->pegc_packed_mode) {
        if ((off & 0x7fffu) <= 0x7ffeu) {
            const uint32_t addr     = (((uint32_t) (v->pegc_bank[bank_idx] & 0x0fu) << 15) | (off & 0x7fffu)) & 0x7ffffu;
            v->ext_gvram[addr]      = (uint8_t) val;
            v->ext_gvram[addr + 1u] = (uint8_t) (val >> 8);
            return;
        }
        pc98_pegc_vram_write8(v, off, (uint8_t) val);
        pc98_pegc_vram_write8(v, off + 1u, (uint8_t) (val >> 8));
        return;
    }
    if (!(off & 1u)) {
        pegc_planar_write(v, off * 8u, val, 16u);
        return;
    }
    pc98_pegc_vram_write8(v, off, (uint8_t) val);
    pc98_pegc_vram_write8(v, off + 1u, (uint8_t) (val >> 8));
}

void
pc98_pegc_vram_write32(pc98_video_t *v, uint32_t off, uint32_t val)
{
    const uint32_t bank_idx = off >> 15;
    if (bank_idx > 1u)
        return;
    if (v->pegc_packed_mode && (off & 0x7fffu) <= 0x7ffcu) {
        const uint32_t addr     = (((uint32_t) (v->pegc_bank[bank_idx] & 0x0fu) << 15) | (off & 0x7fffu)) & 0x7ffffu;
        v->ext_gvram[addr]      = (uint8_t) val;
        v->ext_gvram[addr + 1u] = (uint8_t) (val >> 8);
        v->ext_gvram[addr + 2u] = (uint8_t) (val >> 16);
        v->ext_gvram[addr + 3u] = (uint8_t) (val >> 24);
        return;
    }
    if (!v->pegc_packed_mode && !(off & 3u)) {
        pegc_planar_write(v, off * 8u, val, 32u);
        return;
    }
    pc98_pegc_vram_write16(v, off, (uint16_t) val);
    pc98_pegc_vram_write16(v, off + 2u, (uint16_t) (val >> 16));
}
