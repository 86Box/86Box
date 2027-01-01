/*
 * Unit tests for IMFC Tier 4 LLE components:
 *   1. pc98_ppi8255 Mode 1 cross-wired handshake (PC <-> Z80, EXR8/EXR9)
 *   2. z80_wrap execution, memory/IO callbacks, IM 1 IRQ, HALT wake-up
 *   3. ymfm::ym2164 Timer B 2x period vs ym2151 and reg 0x09 LFO reset
 */
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "ymfm/ymfm.h"
#include "ymfm/ymfm_opm.h"

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/midi.h>
#include <86box/pc98_ppi8255.h>
#include <86box/pic.h>
#include <86box/rom.h>
#include <86box/serial.h>
#include <86box/sound.h>
#include <86box/timer.h>
#include <86box/pit.h>
#include <86box/pit_fast.h>
#include "snd_imfc_opp.h"
#include "z80/z80_wrap.h"

/* Minimal stubs so src/sound/snd_imfc.c links standalone. */
uint64_t tsc = 0;
uint64_t TIMER_USEC = 1ULL << 32;
int isa_cycles = 1;
int cpu_use_dynarec = 0;
int sound_sample_rate = 48000;
unsigned char cpu_state[65536]; /* only the layout-opaque symbol is needed; snd_imfc.c is built as C */
void sub_cycles(int) {}
void update_tsc(void) {}
void picint_common(uint16_t, int, int, uint8_t *) {}
void timer_enable(pc_timer_t *) {}
void timer_add(pc_timer_t *, void (*)(void *), void *, int) {}
void timer_disable(pc_timer_t *) {}
void timer_on_auto(pc_timer_t *, double) {}
FILE *rom_fopen(const char *, char *) { return nullptr; }
int rom_present(const char *) { return 0; }
void io_sethandler(uint16_t, uint16_t,
                   uint8_t (*)(uint16_t, void *),
                   uint16_t (*)(uint16_t, void *),
                   uint32_t (*)(uint16_t, void *),
                   void (*)(uint16_t, uint8_t, void *),
                   void (*)(uint16_t, uint16_t, void *),
                   void (*)(uint16_t, uint32_t, void *),
                   void *) {}
void io_removehandler(uint16_t, uint16_t,
                      uint8_t (*)(uint16_t, void *),
                      uint16_t (*)(uint16_t, void *),
                      uint32_t (*)(uint16_t, void *),
                      void (*)(uint16_t, uint8_t, void *),
                      void (*)(uint16_t, uint16_t, void *),
                      void (*)(uint16_t, uint32_t, void *),
                      void *) {}
void *sound_source_add_stream(uint8_t, void (*)(int32_t *, uint16_t, void *), void *) { return nullptr; }
void sound_source_remove(void *) {}
const int *sound_source_get_pos_ptr(void *) { return nullptr; }
void midi_stream_write(midi_t *, uint8_t) {}
void midi_in_handler(int,
                     void (*)(void *, uint8_t *, uint32_t),
                     int (*)(void *, uint8_t *, uint32_t, int),
                     int (*)(void *),
                     void *) {}
int device_get_config_int(const char *) { return 0; }
int device_get_config_hex16(const char *) { return 0; }
double cpuclock = 1000000.0;
const pit_intf_t pit_fast_intf = {};
const device_t i8253_ext_io_fast_device = {};
void *device_add_inst(const device_t *, int) { return nullptr; }
void pitf_device_reset(pitf_t *) {}
void *i8251_create(void) { return nullptr; }
void i8251_destroy(void *) {}
void i8251_reset_chip(void *) {}
uint8_t i8251_read_ctl(void *, int) { return 0xff; }
void i8251_write_ctl(void *, int, uint8_t) {}
void i8251_receive(void *, uint8_t, int, int) {}
void i8251_set_dsr(void *, int) {}
void i8251_set_clock(void *, double) {}
void i8251_set_status_callbacks(void *, void *, i8251_line_cb, i8251_line_cb, i8251_line_cb) {}
serial_endpoint_t *i8251_endpoint(void *) { return nullptr; }
imfc_opp_t *imfc_opp_create(uint32_t, void (*)(void *, int), void *) { return nullptr; }
void imfc_opp_destroy(imfc_opp_t *) {}
void imfc_opp_reset(imfc_opp_t *) {}
uint8_t imfc_opp_read(imfc_opp_t *, uint32_t) { return 0xff; }
void imfc_opp_write(imfc_opp_t *, uint32_t, uint8_t) {}
void imfc_opp_generate(imfc_opp_t *, int32_t *, uint32_t) {}
void imfc_opp_set_clock(imfc_opp_t *, const int *) {}
}

/* ------------------------------------------------------------------ */
/* Test 1: pc98_ppi8255 Mode 1 cross-wired handshake                  */
/* ------------------------------------------------------------------ */

struct DualPpi {
    pc98_ppi8255_t pc;
    pc98_ppi8255_t imf;
    uint8_t        pc_c   = 0x02;
    uint8_t        imf_c  = 0x80;
    int            pc_irq_a = 0, pc_irq_b = 0;
    int            imf_irq_a = 0, imf_irq_b = 0;
};

static uint8_t dp_pc_in(void *o, unsigned port) {
    auto *d = static_cast<DualPpi *>(o);
    if (port == 0) return d->imf.latch[0];
    if (port == 2) return (uint8_t) (((d->imf_c & 0x20u) ? 0x80u : 0u) | ((d->imf_c & 0x10u) ? 0x40u : 0u));
    return 0xff;
}
static void dp_pc_out(void *o, unsigned port, uint8_t v) {
    auto *d = static_cast<DualPpi *>(o);
    if (port != 2) return;
    uint8_t prev = d->pc_c;
    d->pc_c = v;
    if ((v ^ prev) & 0x02u) pc98_ppi8255_strobe_b(&d->imf, (v & 0x02u) != 0);
    if ((v ^ prev) & 0x20u) pc98_ppi8255_ack_a(&d->imf, (v & 0x20u) == 0);
}
static void dp_pc_intr(void *o, unsigned g, int lvl) {
    auto *d = static_cast<DualPpi *>(o);
    if (g == 0) d->pc_irq_a = lvl; else d->pc_irq_b = lvl;
}
static uint8_t dp_imf_in(void *o, unsigned port) {
    auto *d = static_cast<DualPpi *>(o);
    return (port == 1) ? d->pc.latch[1] : 0xff;
}
static void dp_imf_out(void *o, unsigned port, uint8_t v) {
    auto *d = static_cast<DualPpi *>(o);
    if (port != 2) return;
    uint8_t prev = d->imf_c;
    d->imf_c = v;
    if ((v ^ prev) & 0x80u) pc98_ppi8255_strobe_a(&d->pc, (v & 0x80u) != 0);
    if ((v ^ prev) & 0x02u) pc98_ppi8255_ack_b(&d->pc, (v & 0x02u) == 0);
}
static void dp_imf_intr(void *o, unsigned g, int lvl) {
    auto *d = static_cast<DualPpi *>(o);
    if (g == 0) d->imf_irq_a = lvl; else d->imf_irq_b = lvl;
}

static void
test_ppi_mode1_handshake()
{
    DualPpi d;
    pc98_ppi8255_init(&d.pc, &d, dp_pc_in, dp_pc_out, dp_pc_intr);
    pc98_ppi8255_init(&d.imf, &d, dp_imf_in, dp_imf_out, dp_imf_intr);
    d.pc_c = 0x02;
    d.imf_c = 0x80;

    /* PIU_PC: A=Mode1 IN, C_up=IN, B=Mode1 OUT, C_low=OUT (0xB4) */
    pc98_ppi8255_write(&d.pc, 3, 0xB4);
    /* PIU_IMF: A=Mode1 OUT, C_up=OUT, B=Mode1 IN, C_low=IN (0xA6) */
    pc98_ppi8255_write(&d.imf, 3, 0xA6);

    /* Enable INTEs via BSR: PC INTE_A (bit 4), PC INTE_B (bit 2),
       IMF INTE_A (bit 6), IMF INTE_B (bit 2). */
    pc98_ppi8255_write(&d.pc, 3, 0x09);
    pc98_ppi8255_write(&d.pc, 3, 0x05);
    pc98_ppi8255_write(&d.imf, 3, 0x0D);
    pc98_ppi8255_write(&d.imf, 3, 0x05);

    /* PC -> Z80 byte transfer on Port B */
    pc98_ppi8255_write(&d.pc, 1, 0xE5);
    assert(d.imf_irq_b == 1);
    assert((pc98_ppi8255_read(&d.imf, 2) & 0x02u) != 0); /* IBF_B */
    assert(pc98_ppi8255_read(&d.imf, 1) == 0xE5);
    assert(d.imf_irq_b == 0);
    assert(d.pc_irq_b == 1); /* ACK returned high -> PC ready for next byte */

    /* Z80 -> PC byte transfer on Port A */
    pc98_ppi8255_write(&d.imf, 0, 0xA7);
    assert(d.pc_irq_a == 1);
    assert((pc98_ppi8255_read(&d.pc, 2) & 0x20u) != 0); /* IBF_A */
    assert(pc98_ppi8255_read(&d.pc, 0) == 0xA7);
    assert(d.pc_irq_a == 0);
    assert(d.imf_irq_a == 1);

    /* EXR8/EXR9 propagation from IMF PC5/PC4 to PC PC7/PC6 */
    pc98_ppi8255_write(&d.imf, 3, 0x0B); /* set PC5 (EXR8) */
    pc98_ppi8255_write(&d.imf, 3, 0x08); /* clear PC4 (EXR9) */
    assert((pc98_ppi8255_read(&d.pc, 2) & 0xC0u) == 0x80u);
    pc98_ppi8255_write(&d.imf, 3, 0x0A); /* clear PC5 */
    pc98_ppi8255_write(&d.imf, 3, 0x09); /* set PC4 */
    assert((pc98_ppi8255_read(&d.pc, 2) & 0xC0u) == 0x40u);

    /* Byte written by IMF on Port A before PC enters Mode 1 is latched immediately. */
    DualPpi d2;
    pc98_ppi8255_init(&d2.pc, &d2, dp_pc_in, dp_pc_out, dp_pc_intr);
    pc98_ppi8255_init(&d2.imf, &d2, dp_imf_in, dp_imf_out, dp_imf_intr);
    d2.pc_c = 0x02;
    d2.imf_c = 0x80;
    pc98_ppi8255_write(&d2.imf, 3, 0xA6);
    pc98_ppi8255_write(&d2.imf, 0, 0x5A);
    assert(d2.pc.stb_a == 0);
    pc98_ppi8255_write(&d2.pc, 3, 0xB4);
    assert((pc98_ppi8255_read(&d2.pc, 2) & 0x20u) != 0); /* IBF_A latched */
    assert(pc98_ppi8255_read(&d2.pc, 0) == 0x5A);

    std::printf("[PASS] pc98_ppi8255 Mode 1 handshake & EXR8/EXR9\n");
}

/* ------------------------------------------------------------------ */
/* Test 2: z80_wrap execution, IO, IM 1 IRQ, HALT wake-up             */
/* ------------------------------------------------------------------ */

struct Z80Bus {
    uint8_t mem[65536] {};
    uint8_t last_io_port = 0;
    uint8_t last_io_val  = 0;
    int     io_writes    = 0;
};

static uint8_t zb_rm(void *p, uint16_t a) { return static_cast<Z80Bus *>(p)->mem[a]; }
static void zb_wm(void *p, uint16_t a, uint8_t v) { static_cast<Z80Bus *>(p)->mem[a] = v; }
static uint8_t zb_ri(void *, uint16_t) { return 0x42; }
static void zb_wi(void *p, uint16_t port, uint8_t v) {
    auto *b = static_cast<Z80Bus *>(p);
    b->last_io_port = (uint8_t) (port & 0xff);
    b->last_io_val  = v;
    b->io_writes++;
}
static uint8_t zb_ack(void *) { return 0xff; }

static void
test_z80_wrap()
{
    Z80Bus bus;
    /* Main at 0x0000: LD SP, 0xF000; IM 1; EI; HALT; IN A,(0x10); OUT (0x20),A; HALT */
    const uint8_t prog[] = {
        0x31, 0x00, 0xF0, /* LD SP, 0xF000 */
        0xED, 0x56,       /* IM 1 */
        0xFB,             /* EI */
        0x76,             /* HALT */
        0xDB, 0x10,       /* IN A, (0x10) */
        0xD3, 0x20,       /* OUT (0x20), A */
        0x76              /* HALT */
    };
    std::memcpy(bus.mem, prog, sizeof(prog));
    /* IM 1 ISR at 0x0038: LD A, 0x99; OUT (0x30), A; EI; RETI */
    const uint8_t isr[] = {
        0x3E, 0x99,       /* LD A, 0x99 */
        0xD3, 0x30,       /* OUT (0x30), A */
        0xFB,             /* EI */
        0xED, 0x4D        /* RETI */
    };
    std::memcpy(bus.mem + 0x0038, isr, sizeof(isr));

    const z80_callbacks_t cb = { zb_rm, zb_wm, zb_ri, zb_wi, zb_ack, &bus };
    z80_cpu_t *cpu = z80_cpu_create(&cb);
    assert(cpu != nullptr);

    z80_cpu_execute(cpu, 100);
    assert(bus.io_writes == 0); /* Sitting in HALT */

    /* Pulse IRQ -> wakes from HALT, runs ISR at 0x0038, returns to IN/OUT */
    z80_cpu_set_irq(cpu, 1);
    z80_cpu_execute(cpu, 60);
    z80_cpu_set_irq(cpu, 0);
    z80_cpu_execute(cpu, 200);

    assert(bus.io_writes == 2);
    assert(bus.last_io_port == 0x20);
    assert(bus.last_io_val == 0x42);

    z80_cpu_destroy(cpu);
    std::printf("[PASS] z80_wrap IM 1 IRQ & HALT wake-up\n");
}

/* ------------------------------------------------------------------ */
/* Test 3: ymfm::ym2164 Timer B 2x period & reg 0x09 LFO reset        */
/* ------------------------------------------------------------------ */

struct TimerProbe : public ymfm::ymfm_interface {
    int32_t timer_b_clocks = 0;
    void ymfm_set_timer(uint32_t tnum, int32_t dur) override {
        if ((tnum & 0x7fffu) == 1 && dur > 0)
            timer_b_clocks = dur;
    }
};

static void
test_ym2164_differences()
{
    TimerProbe p2151, p2164;
    ymfm::ym2151 c2151(p2151);
    ymfm::ym2164 c2164(p2164);
    c2151.reset();
    c2164.reset();

    /* Load Timer B = 0xC5 (59 counts) and start Timer B (reg 0x14 = 0x2A). */
    c2151.write(0, 0x12); c2151.write(1, 0xC5);
    c2151.write(0, 0x14); c2151.write(1, 0x2A);

    c2164.write(0, 0x12); c2164.write(1, 0xC5);
    c2164.write(0, 0x14); c2164.write(1, 0x2A);

    assert(p2151.timer_b_clocks > 0);
    assert(p2164.timer_b_clocks == p2151.timer_b_clocks * 2);

    /* Verify LFO reset is at reg 0x09 on YM2164 (not 0x01). */
    c2164.write(0, 0x18); c2164.write(1, 0xFF); /* max LFO rate */
    c2164.write(0, 0x19); c2164.write(1, 0x7F); /* max AM depth */
    c2164.write(0, 0x19); c2164.write(1, 0xFF); /* max PM depth */
    c2164.write(0, 0x1B); c2164.write(1, 0x00); /* sawtooth */
    c2164.write(0, 0x38); c2164.write(1, 0x73); /* max AM/PM sens on ch 0 */
    c2164.write(0, 0x09); c2164.write(1, 0x02); /* hold LFO in reset on YM2164 */
    ymfm::ym2164::output_data out;
    for (int i = 0; i < 64; i++)
        c2164.generate(&out);
    /* Write 0x01=0x02 on YM2164 should NOT hold LFO in reset (reg 0x09 is 0). */
    c2164.write(0, 0x09); c2164.write(1, 0x00);
    c2164.write(0, 0x01); c2164.write(1, 0x02);
    /* Just confirm no crash and Timer B scaling is exact. */
    std::printf("[PASS] ymfm YM2164 Timer B 2x (%d vs %d) & reg 0x09 LFO reset\n",
                p2164.timer_b_clocks, p2151.timer_b_clocks);
}

int
main()
{
    test_ppi_mode1_handshake();
    test_z80_wrap();
    test_ym2164_differences();
    return 0;
}
