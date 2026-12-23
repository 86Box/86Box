/* NEC PC-98 video core, dual uPD7220 and display I/O ports. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vid_pc98_core.h"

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
    upd7220_init(&v->graph_gdc, v, pc98_gvram_gdc_read, pc98_gvram_gdc_write);
    pc98_video_reset(v);
}

void
pc98_video_reset(pc98_video_t *v)
{
    memset(v->gvram, 0, sizeof(v->gvram));
    memset(v->tvram, 0, sizeof(v->tvram));
    memset(v->ext_gvram, 0, sizeof(v->ext_gvram));
    memset(&v->grcg, 0, sizeof(v->grcg));
    pc98_egc_reset(&v->egc);
    v->egc_enabled = 0;
    v->cpu_page = v->display_page = 0;
    v->font_addr                  = 0;
    v->font_line                  = 0;
    v->font_lr                    = 0;
    v->kac                        = 0;
    memset(v->palette, 0, sizeof(v->palette));
    v->palette_index = 0;
    memset(v->analog_palette, 0, sizeof(v->analog_palette));
    pc98_pegc_reset(v);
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
            pc98_grcg_tile_write(v, data);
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
                pc98_egc_reg_write(v, reg, word, mask);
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
        pc98_egc_reg_write(v, (port - 0x04a0) >> 1, data, 0xffff);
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
