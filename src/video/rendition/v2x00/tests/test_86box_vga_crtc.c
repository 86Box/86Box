/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-059: exercise 86Box's *actual* indexed VGA CRTC implementation.
 * This test links 86Box's vid_vga.c with only its SVGA/platform dependencies
 * stubbed; it is not a full emulator or a chipset/BIOS test.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/timer.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_vga.h>

static monitor_t test_monitor;
monitor_t *video_monitor_pending = &test_monitor;
int ibm8514_active;
int xga_active;
static unsigned generic_outs, timing_recalculations;

/* The 86Box indexed VGA register I/O is the unit under test here; these
 * substitutes let the real VGA front-end be linked without all of 86Box. */
void svga_out(uint16_t port, uint8_t val, void *priv) {
    (void)port;
    (void)val;
    (void)priv;
    ++generic_outs;
}
uint8_t svga_in(uint16_t port, void *priv) {
    (void)port;
    (void)priv;
    return 0xff;
}
void svga_recalctimings(svga_t *svga) {
    (void)svga;
    ++timing_recalculations;
}
/* The global standalone-VGA device descriptors in vid_vga.c reference
 * initialization functions even when the test only calls vga_in/out. Clang
 * sanitizers retain those metadata references; satisfy them with unused
 * test-only substitutes rather than excluding the real VGA code from ASan. */
int svga_init(const device_t *info, svga_t *svga, void *priv, int memsize, void (*recalc)(svga_t *),
              uint8_t (*read_port)(uint16_t, void *), void (*write_port)(uint16_t, uint8_t, void *),
              void (*cursor)(svga_t *, int), void (*overlay)(svga_t *, int)) {
    (void)info;
    svga->monitor = video_monitor_pending;
    (void)priv;
    (void)memsize;
    (void)recalc;
    (void)read_port;
    (void)write_port;
    (void)cursor;
    (void)overlay;
    return 0;
}
void svga_close(svga_t *svga) {
    (void)svga;
}
int rom_init(rom_t *r, const char *f, uint32_t a, int s, int m, int o, uint32_t fl) {
    (void)r;
    (void)f;
    (void)a;
    (void)s;
    (void)m;
    (void)o;
    (void)fl;
    return 0;
}
int rom_present(const char *name) {
    (void)name;
    return 1;
}
const char *machine_get_internal_name(void) {
    return "test";
}
uint32_t video_timing_generation = 1;
void video_timing_update(video_timing_t *timing) { timing->generation = video_timing_generation; }
void video_inform_card(video_timing_t *timing, const video_timings_t *desc, int type, monitor_t *monitor)
{
    if (timing) {
        timing->desc       = desc;
        timing->generation = video_timing_generation;
    }
    (void) type;
    (void) monitor;
}
void mem_mapping_disable(mem_mapping_t *m) {
    (void)m;
}
void mem_mapping_enable(mem_mapping_t *m) {
    (void)m;
}
void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *),
                   uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *),
                   void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *),
                   void (*ol)(uint16_t, uint32_t, void *), void *p) {
    (void)b;
    (void)s;
    (void)ib;
    (void)iw;
    (void)il;
    (void)ob;
    (void)ow;
    (void)ol;
    (void)p;
}
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *),
                      uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *),
                      void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *),
                      void (*ol)(uint16_t, uint32_t, void *), void *p) {
    (void)b;
    (void)s;
    (void)ib;
    (void)iw;
    (void)il;
    (void)ob;
    (void)ow;
    (void)ol;
    (void)p;
}

int main(void) {
    vga_t card;
    unsigned before;
    memset(&card, 0, sizeof(card));
    card.svga.miscout = 0x01u;
    card.svga.monitor = &test_monitor;
    test_monitor.mon_changeframecount = 3u;

    /* 3D4 selects a CRTC register, 3D5 writes it. The previous adapter
     * called svga_out directly, which implements neither operation. */
    before = generic_outs;
    vga_out(0x3d4u, 0x0cu, &card);
    assert(card.svga.crtcreg == 0x0cu);
    assert(generic_outs == before);
    vga_out(0x3d5u, 0x37u, &card);
    assert(card.svga.crtc[0x0c] == 0x37u);
    assert(card.svga.memaddr_latch == 0x3700u);
    assert(vga_in(0x3d5u, &card) == 0x37u);

    /* CRTC protection must remain in the official 86Box code path. */
    vga_out(0x3d4u, 0x11u, &card);
    vga_out(0x3d5u, 0x80u, &card);
    vga_out(0x3d4u, 0x00u, &card);
    vga_out(0x3d5u, 0x66u, &card);
    assert(card.svga.crtc[0] == 0x00u);
    vga_out(0x3d4u, 0x11u, &card);
    vga_out(0x3d5u, 0x00u, &card);
    vga_out(0x3d4u, 0x00u, &card);
    vga_out(0x3d5u, 0x5fu, &card);
    assert(card.svga.crtc[0] == 0x5fu);
    assert(timing_recalculations > 0u);

    /* Mono-port aliasing is owned by the real VGA front-end too. */
    card.svga.miscout = 0x00u;
    vga_out(0x3b4u, 0x0du, &card);
    vga_out(0x3b5u, 0x19u, &card);
    assert(card.svga.crtc[0x0d] == 0x19u);
    assert(vga_in(0x3b5u, &card) == 0x19u);

    puts("PASS: real 86Box VGA CRTC, protected writes, start address and monochrome ports");
    return 0;
}
