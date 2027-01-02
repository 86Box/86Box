/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Host services for the SVGA core test and benchmark. They link
 *          vid_svga.c and vid_svga_render.c on their own and call the
 *          renderers and memory functions directly, so most of these only
 *          have to exist.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/timer.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_svga_render.h>

#include "vid_svga_core_stubs.h"

static monitor_t   stub_monitor;
static uint32_t    table_15to32[65536];
static uint32_t    table_16to32[65536];
static dbcs_font_t font[16384];
static dbcs_font_t font_user[192];

monitor_t      *video_monitor_pending = &stub_monitor;
monitor_t      *video_primary_monitor = &stub_monitor;
uint64_t        tsc;
double          cpuclock = 33333333.0;
uint64_t        TIMER_USEC;
int             frames;
int             machine;
int             ibm8514_active;
int             xga_active;
vga_window_t    vga_window;
uint64_t        VGACONST1;
uint64_t        VGACONST2;
cpu_state_t     cpu_state;
uint8_t         edatlookup[4][4];
int             enable_overscan;
int             disable_doubling;
int             suppress_overscan;
double          isa_timing;
double          bus_timing;
double          pci_timing;
int             is386;
dbcs_font_t    *fontdatksc5601      = font;
dbcs_font_t    *fontdatksc5601_user = font_user;
int             vid_cga_contrast;
int             video_grayscale;
int             video_graytype;
uint32_t       *video_6to8;
uint32_t       *video_8togs;
uint32_t       *video_8to32;
uint32_t       *video_15to32            = table_15to32;
uint32_t       *video_16to32            = table_16to32;
uint32_t        video_timing_generation = 1;
const machine_t machines[]              = {
    { .bus_flags = MACHINE_AT },
    { .bus_flags = MACHINE_MCA },
};

call_log_t *call_log;

void
log_call(uint32_t kind, uint32_t addr, uint32_t val)
{
    if (!call_log)
        return;
    if (call_log->n < MAX_CALLS)
        call_log->calls[call_log->n++] = (call_t) { kind, addr, val };
    else
        abort();
}

void
stubs_init(uint64_t seed)
{
    uint8_t *f = (uint8_t *) font;
    uint8_t *u = (uint8_t *) font_user;

    for (int i = 0; i < 65536; i++) {
        table_15to32[i] = (uint32_t) rng_next(&seed);
        table_16to32[i] = (uint32_t) rng_next(&seed);
    }
    for (size_t i = 0; i < sizeof(font); i++)
        f[i] = (uint8_t) (rng_next(&seed) >> 32);
    for (size_t i = 0; i < sizeof(font_user); i++)
        u[i] = (uint8_t) (rng_next(&seed) >> 32);

    /* As video_init() builds it. */
    for (int c = 0; c < 4; c++) {
        for (int d = 0; d < 4; d++) {
            edatlookup[c][d] = 0;
            if (c & 1)
                edatlookup[c][d] |= 1;
            if (d & 1)
                edatlookup[c][d] |= 2;
            if (c & 2)
                edatlookup[c][d] |= 0x10;
            if (d & 2)
                edatlookup[c][d] |= 0x20;
        }
    }
}

/* Like the real ones, these do nothing unless an XGA is attached. */
void
xga_write_test(uint32_t addr, uint8_t val, void *priv)
{
    if (xga_active && ((svga_t *) priv)->xga)
        log_call(CALL_XGA_WRITE, addr, val);
}

uint8_t
xga_read_test(uint32_t addr, void *priv)
{
    if (xga_active && ((svga_t *) priv)->xga)
        log_call(CALL_XGA_READ, addr, 0);
    return 0x00;
}

void video_timing_update(video_timing_t *timing) { timing->generation = video_timing_generation; }

void pclog(const char *fmt, ...) { (void) fmt; }
void pclog_ex(const char *fmt, va_list ap) { (void) fmt; (void) ap; }
void fatal(const char *fmt, ...) { (void) fmt; abort(); }

void timer_enable(pc_timer_t *timer) { (void) timer; }
void timer_disable(pc_timer_t *timer) { (void) timer; }
void timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer)
{
    (void) timer; (void) callback; (void) priv; (void) start_timer;
}

void video_wait_for_buffer_monitor(monitor_t *monitor) { (void) monitor; }
void video_blit_memtoscreen_monitor(int x, int y, int w, int h, monitor_t *monitor) { (void) x; (void) y; (void) w; (void) h; (void) monitor; }
uint8_t video_force_resize_get_monitor(monitor_t *monitor) { (void) monitor; return 0; }
void video_force_resize_set_monitor(uint8_t res, monitor_t *monitor) { (void) res; (void) monitor; }
void set_screen_size_monitor(int x, int y, monitor_t *monitor) { (void) x; (void) y; (void) monitor; }
void video_lightpen_hsync(monitor_t *monitor) { (void) monitor; }
void video_lightpen_vsync(monitor_t *monitor) { (void) monitor; }
void video_lightpen_check_trigger_strobe(int x_offset, int y, int x_offset_from_hsync, int firstline, double pix_clock, monitor_t *monitor)
{
    (void) x_offset; (void) y; (void) x_offset_from_hsync; (void) firstline; (void) pix_clock; (void) monitor;
}

void mem_debug_add(uint8_t (*read_b)(uint32_t addr, void *priv), void (*write_b)(uint32_t addr, uint8_t val, void *priv), mem_debug_ptr_t debug_ptr)
{
    (void) read_b; (void) write_b; (void) debug_ptr;
}
void
mem_mapping_add(mem_mapping_t *map, uint32_t base, uint32_t size,
                uint8_t (*read_b)(uint32_t addr, void *priv), uint16_t (*read_w)(uint32_t addr, void *priv), uint32_t (*read_l)(uint32_t addr, void *priv),
                void (*write_b)(uint32_t addr, uint8_t val, void *priv), void (*write_w)(uint32_t addr, uint16_t val, void *priv), void (*write_l)(uint32_t addr, uint32_t val, void *priv),
                uint8_t *exec, uint32_t flags, void *priv)
{
    map->enable = 1;
    (void) base; (void) size; (void) read_b; (void) read_w; (void) read_l;
    (void) write_b; (void) write_w; (void) write_l; (void) exec; (void) flags; (void) priv;
}
void mem_mapping_enable(mem_mapping_t *map) { map->enable = 1; }
void mem_mapping_disable(mem_mapping_t *map) { map->enable = 0; }
void mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size) { (void) map; (void) base; (void) size; }

/* Only reached through an attached 8514/A or XGA display. */
void ibm8514_set_poll(svga_t *svga) { (void) svga; abort(); }
void ibm8514_recalctimings(svga_t *svga) { (void) svga; abort(); }
void ibm8514_output_recalctimings(svga_t *svga) { (void) svga; abort(); }
void ibm8514_redraw(svga_t *svga) { (void) svga; abort(); }
void xga_set_poll(svga_t *svga) { (void) svga; abort(); }
void xga_recalctimings(svga_t *svga) { (void) svga; abort(); }

/* Only called by the register handlers and svga_recalctimings(). */
void
mem_mapping_set_handler(mem_mapping_t *map,
                        uint8_t (*read_b)(uint32_t addr, void *priv), uint16_t (*read_w)(uint32_t addr, void *priv), uint32_t (*read_l)(uint32_t addr, void *priv),
                        void (*write_b)(uint32_t addr, uint8_t val, void *priv), void (*write_w)(uint32_t addr, uint16_t val, void *priv), void (*write_l)(uint32_t addr, uint32_t val, void *priv))
{
    (void) map; (void) read_b; (void) read_w; (void) read_l; (void) write_b; (void) write_w; (void) write_l;
}

/* Byte handlers of the ports below 400h, for tests that use the ports. */
#define IO_PORTS    0x4700
#define IO_HANDLERS 4

static struct {
    uint8_t (*inb)(uint16_t port, void *priv);
    void    (*outb)(uint16_t port, uint8_t val, void *priv);
    void     *priv;
} io_handlers[IO_PORTS][IO_HANDLERS];

uint8_t
stub_inb(uint16_t port)
{
    uint8_t ret = 0xff;

    for (int i = 0; i < IO_HANDLERS; i++) {
        if (io_handlers[port][i].inb)
            ret &= io_handlers[port][i].inb(port, io_handlers[port][i].priv);
    }
    return ret;
}

void
stub_outb(uint16_t port, uint8_t val)
{
    for (int i = 0; i < IO_HANDLERS; i++) {
        if (io_handlers[port][i].outb)
            io_handlers[port][i].outb(port, val, io_handlers[port][i].priv);
    }
}

void
io_sethandler(uint16_t base, uint16_t size,
              uint8_t (*inb)(uint16_t port, void *priv), uint16_t (*inw)(uint16_t port, void *priv), uint32_t (*inl)(uint16_t port, void *priv),
              void (*outb)(uint16_t port, uint8_t val, void *priv), void (*outw)(uint16_t port, uint16_t val, void *priv), void (*outl)(uint16_t port, uint32_t val, void *priv),
              void *priv)
{
    (void) inw; (void) inl; (void) outw; (void) outl;
    for (uint32_t port = base; (port < ((uint32_t) base + size)) && (port < IO_PORTS); port++) {
        int i = 0;
        int k = 0;

        /* As the real one, this adds no handler twice. */
        while ((k < IO_HANDLERS) && ((io_handlers[port][k].inb != inb) || (io_handlers[port][k].outb != outb) || (io_handlers[port][k].priv != priv)))
            k++;
        if (k < IO_HANDLERS)
            continue;
        while ((i < IO_HANDLERS) && (io_handlers[port][i].inb || io_handlers[port][i].outb))
            i++;
        if (i == IO_HANDLERS)
            abort();
        io_handlers[port][i].inb  = inb;
        io_handlers[port][i].outb = outb;
        io_handlers[port][i].priv = priv;
    }
}
void
io_removehandler(uint16_t base, uint16_t size,
                 uint8_t (*inb)(uint16_t port, void *priv), uint16_t (*inw)(uint16_t port, void *priv), uint32_t (*inl)(uint16_t port, void *priv),
                 void (*outb)(uint16_t port, uint8_t val, void *priv), void (*outw)(uint16_t port, uint16_t val, void *priv), void (*outl)(uint16_t port, uint32_t val, void *priv),
                 void *priv)
{
    (void) inw; (void) inl; (void) outw; (void) outl;
    for (uint32_t port = base; (port < ((uint32_t) base + size)) && (port < IO_PORTS); port++) {
        for (int i = 0; i < IO_HANDLERS; i++) {
            if ((io_handlers[port][i].inb == inb) && (io_handlers[port][i].outb == outb) && (io_handlers[port][i].priv == priv)) {
                io_handlers[port][i].inb  = NULL;
                io_handlers[port][i].outb = NULL;
                break;
            }
        }
    }
}
int machine_has_bus(int m, uintptr_t bus_flags) { return (machines[m].bus_flags & bus_flags) != 0; }
void bt481_render_24bpp_lowres(svga_t *svga) { (void) svga; abort(); }
void bt481_render_24bpp_highres(svga_t *svga) { (void) svga; abort(); }
