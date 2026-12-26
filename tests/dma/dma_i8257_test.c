/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests of the KR580IK57 (Intel 8257) DMA controller as wired in
 *          the EC 1834, through its ports and through dma.h. The I/O space,
 *          memory and the CPU are stubs.
 *
 * Authors: Falk Ahlendorf
 *
 *          Copyright 2026 Falk Ahlendorf.
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/ec1834.h>
#include <86box/io.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/pic.h>
#include <86box/timer.h>

/* ---- The machine, as stubs ---- */

typedef struct {
    uint8_t (*inb)(uint16_t addr, void *priv);
    void (*outb)(uint16_t addr, uint8_t val, void *priv);
    void *priv;
} port_handler_t;

static port_handler_t ports[0x100];

void
io_sethandler(uint16_t base, uint16_t size,
              uint8_t (*inb)(uint16_t addr, void *priv), uint16_t (*inw)(uint16_t addr, void *priv),
              uint32_t (*inl)(uint16_t addr, void *priv), void (*outb)(uint16_t addr, uint8_t val, void *priv),
              void (*outw)(uint16_t addr, uint16_t val, void *priv), void (*outl)(uint16_t addr, uint32_t val, void *priv),
              void *priv)
{
    (void) inw;
    (void) inl;
    (void) outw;
    (void) outl;
    for (int i = base; (i < (base + size)) && (i < 0x100); i++)
        ports[i] = (port_handler_t) { inb, outb, priv };
}

void
io_removehandler(uint16_t base, uint16_t size,
                 uint8_t (*inb)(uint16_t addr, void *priv), uint16_t (*inw)(uint16_t addr, void *priv),
                 uint32_t (*inl)(uint16_t addr, void *priv), void (*outb)(uint16_t addr, uint8_t val, void *priv),
                 void (*outw)(uint16_t addr, uint16_t val, void *priv), void (*outl)(uint16_t addr, uint32_t val, void *priv),
                 void *priv)
{
    (void) base;
    (void) size;
    (void) inb;
    (void) inw;
    (void) inl;
    (void) outb;
    (void) outw;
    (void) outl;
    (void) priv;
}

uint8_t
inb(uint16_t port)
{
    return ports[port].inb ? ports[port].inb(port, ports[port].priv) : 0xff;
}

void
outb(uint16_t port, uint8_t val)
{
    if (ports[port].outb)
        ports[port].outb(port, val, ports[port].priv);
}

uint16_t inw(uint16_t port) { return inb(port); }
void     outw(uint16_t port, uint16_t val) { outb(port, val & 0xff); }

static uint8_t test_ram[1 << 20];
static int     mem_accesses;

uint8_t
mem_readb_phys(uint32_t addr)
{
    mem_accesses++;
    return test_ram[addr & 0xfffff];
}

void
mem_writeb_phys(uint32_t addr, uint8_t val)
{
    mem_accesses++;
    test_ram[addr & 0xfffff] = val;
}

/* The 8237 in dma.c links to these, but nothing here gets there. */
uint16_t mem_readw_phys(uint32_t addr) { (void) addr; abort(); }
void     mem_writew_phys(uint32_t addr, uint16_t val) { (void) addr; (void) val; abort(); }
void     mem_read_phys(void *dest, uint32_t addr, int size) { (void) dest; (void) addr; (void) size; abort(); }
void     mem_write_phys(void *src, uint32_t addr, int size) { (void) src; (void) addr; (void) size; abort(); }
uint32_t mem_read_phys_block(void *dest, uint32_t addr, uint32_t len) { (void) dest; (void) addr; (void) len; abort(); }
uint32_t mem_write_phys_block(const void *src, uint32_t addr, uint32_t len) { (void) src; (void) addr; (void) len; abort(); }

static int refreshes;
static int stolen;

void refreshread(void) { refreshes++; }
void refreshread_vx0(void) { abort(); }
void sub_cycles(int c) { stolen += c; }

static CPU      cpu_test = { .rspeed = EC1834_CPU_CLOCK };
CPU            *cpu_s    = &cpu_test;
cpu_state_t     cpu_state;
double          cpu_busspeed = EC1834_CPU_CLOCK;
int             is286;
int             is386;
int             is_nec;
int             machine;
const machine_t machines[1];
uint64_t        tsc;
uint64_t        TIMER_USEC = 1ULL << 32;

int  machine_at_wd76c10_init(const machine_t *model) { (void) model; return 0; }
int  machine_xt_ibm5550_init(const machine_t *model) { (void) model; return 0; }
int  machine_xt_ibm5550m_init(const machine_t *model) { (void) model; return 0; }
int  machine_xt_ibm5535_init(const machine_t *model) { (void) model; return 0; }
void ibm5140_clock_wake(void) { }
void cpu_bus_stall(int clocks) { (void) clocks; }
bool xtce_active(void) { return false; }
bool xtce_dma_try_request_ex(unsigned wait_clocks, void (*cb)(void *), void *priv) { (void) wait_clocks; (void) cb; (void) priv; return false; }
bool xtce_dma_cancel_request_ex(void (*cb)(void *), void *priv) { (void) cb; (void) priv; return false; }
void nmi_raise(void) { }
void ps2_cache_clean(void) { }
void picint_common(uint16_t num, int level, int set, uint8_t *irq_state) { (void) num; (void) level; (void) set; (void) irq_state; }
void timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start) { (void) timer; (void) callback; (void) priv; (void) start; }
void timer_enable(pc_timer_t *timer) { (void) timer; }
void timer_disable(pc_timer_t *timer) { (void) timer; }

void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(2);
}

/* ---- Helpers ---- */

static int   failures;
static void *dev;

#define CHECK_EQ(got, want)                                                       \
    do {                                                                          \
        const long g_ = (long) (got);                                             \
        const long w_ = (long) (want);                                            \
        if (g_ != w_) {                                                           \
            fprintf(stderr, "%s:%i: %s is %lX, not %lX\n", __func__, __LINE__,    \
                    #got, (unsigned long) g_, (unsigned long) w_);                \
            failures++;                                                           \
        }                                                                         \
    } while (0)

#define P_ADDR(ch)  ((ch) << 1)
#define P_COUNT(ch) (((ch) << 1) + 1)
#define P_MODE      0x08
#define P_STATUS    0x08
#define RD          0x8000
#define WR          0x4000

static void
out16(uint16_t port, uint16_t val)
{
    outb(port, val & 0xff);
    outb(port, val >> 8);
}

static uint16_t
in16(uint16_t port)
{
    uint8_t lo = inb(port);

    return lo | (inb(port) << 8);
}

/* A channel set up as the BIOS and drivers do it: with the channel off, then on. */
static void
program(int ch, uint32_t addr, uint16_t tc, uint8_t mode)
{
    static const uint8_t page_port[4] = { 0, 0x83, 0x81, 0x82 };

    outb(P_MODE, mode & ~(1 << ch));
    out16(P_ADDR(ch), addr & 0xffff);
    if (ch)
        outb(page_port[ch], addr >> 16);
    out16(P_COUNT(ch), tc);
    outb(P_MODE, mode);
}

static void
start(void)
{
    memset(ports, 0, sizeof(ports));
    memset(test_ram, 0, sizeof(test_ram));
    mem_accesses = refreshes = stolen = 0;
    dma_core_init();
    dev = dma_i8257_ec1834_device.init(&dma_i8257_ec1834_device);
}

static void
stop(void)
{
    dma_i8257_ec1834_device.close(dev);
}

/* ---- Tests ---- */

/* The BIOS's register test (F000:E110) and refresh set-up (F000:E13C). */
static void
test_bios_post(void)
{
    static const uint8_t pattern[2] = { 0xff, 0x00 };

    for (int p = 0; p < 2; p++) {
        for (uint16_t port = 0; port < 8; port++) {
            outb(port, pattern[p]);
            outb(port, pattern[p]);
            CHECK_EQ(inb(port), pattern[p]);
            CHECK_EQ(inb(port), pattern[p]);
        }
    }

    outb(0x01, 0xff);
    outb(0x01, 0xbf);
    outb(P_MODE, 0x01);

    CHECK_EQ(dma_channel_read(0), 0);
    CHECK_EQ(in16(P_ADDR(0)), 0x0001);
    CHECK_EQ(in16(P_COUNT(0)), RD | 0x3ffe);
}

/* Refresh goes on for ever: 16384 cycles to a TC, with the address running on. */
static void
test_refresh(void)
{
    int tc = 0;

    program(0, 0x0000, RD | 0x3fff, 0x01);
    for (int i = 0; i < 0x3fff; i++)
        tc |= dma_channel_read(0);
    CHECK_EQ(tc, 0);
    CHECK_EQ(inb(P_STATUS), 0x00);
    CHECK_EQ(dma_channel_read(0), DMA_OVER);
    CHECK_EQ(in16(P_ADDR(0)), 0x4000);
    CHECK_EQ(in16(P_COUNT(0)), RD | 0x3fff);
    CHECK_EQ(inb(P_STATUS), 0x01);
    CHECK_EQ(inb(P_STATUS), 0x00);
    CHECK_EQ(dma_channel_read(0), 0);

    /* Eight CPU clocks each, four of them through refreshread(), and no data. */
    CHECK_EQ(refreshes, 0x4001);
    CHECK_EQ(stolen, 0x4001 * 4);
    CHECK_EQ(mem_accesses, 0);

    /* No refresh with the channel off. */
    outb(P_MODE, 0x00);
    CHECK_EQ(dma_channel_read(0), DMA_NODATA);
    CHECK_EQ(refreshes, 0x4001);
    CHECK_EQ(in16(P_ADDR(0)), 0x4001);
}

/* DMATEST stage G1, with the results measured on an EC 1834. */
static void
test_first_last(void)
{
    outb(P_MODE, 0x01);
    outb(P_ADDR(1), 0xa5);
    outb(P_ADDR(1), 0x3c);
    CHECK_EQ(inb(P_ADDR(1)), 0xa5);
    outb(P_MODE, 0x01);
    CHECK_EQ(inb(P_ADDR(1)), 0xa5);
    CHECK_EQ(inb(P_ADDR(1)), 0x3c);

    program(1, 0x2b8e0, RD | 99, 0x01);
    CHECK_EQ(in16(P_ADDR(1)), 0xb8e0);
    CHECK_EQ(in16(P_COUNT(1)), RD | 99);

    /* One flip-flop serves all channels; status reads leave it alone. */
    outb(P_ADDR(1), 0x12);
    (void) inb(P_STATUS);
    outb(P_ADDR(2), 0x34);
    outb(P_MODE, 0x01);
    CHECK_EQ(in16(P_ADDR(1)), 0xb812);
    CHECK_EQ(in16(P_ADDR(2)), 0x3400);

    /* RESET sets it to First and disables the channels. */
    program(1, 0x2b8e0, RD | 99, 0x03);
    (void) inb(P_ADDR(1));
    dma_i8257_ec1834_device.reset(dev);
    CHECK_EQ(inb(P_ADDR(1)), 0xe0);
    CHECK_EQ(dma_channel_readable(1), 0);
}

/* A sector read as the BIOS sets it up (F000:C3D2, C43B and C463). */
static void
test_floppy_read(void)
{
    program(2, 0x5fe00, WR | 511, 0x05);
    CHECK_EQ(dma_mode(2) & 0x0c, 0x04);
    CHECK_EQ(dma_channel_writable(2), 1);
    CHECK_EQ(dma_channel_readable(2), 0);
    CHECK_EQ(dma_channel_read(2), DMA_NODATA);
    dma_set_drq(2, 1);
    CHECK_EQ(dma_get_drq(2), 1);
    dma_set_drq(2, 0);
    CHECK_EQ(dma_get_drq(2), 0);

    for (int i = 0; i < 511; i++)
        CHECK_EQ(dma_channel_write(2, (i * 7) & 0xff), 0);
    CHECK_EQ(in16(P_COUNT(2)), WR);
    CHECK_EQ(dma_channel_write(2, 0xee), DMA_OVER);
    for (int i = 0; i < 511; i++)
        CHECK_EQ(test_ram[0x5fe00 + i], (i * 7) & 0xff);
    CHECK_EQ(test_ram[0x5ffff], 0xee);
    CHECK_EQ(stolen, 512 * 8);
    CHECK_EQ(inb(P_STATUS), 0x04);

    /* The channel goes on past TC, and the page doesn't count. */
    CHECK_EQ(dma_channel_write(2, 0x99), 0);
    CHECK_EQ(test_ram[0x50000], 0x99);
    CHECK_EQ(test_ram[0x60000], 0x00);
    CHECK_EQ(in16(P_ADDR(2)), 0x0001);
    CHECK_EQ(in16(P_COUNT(2)), WR | 0x3ffe);

    /* F000:C7FE turns the channel off. */
    outb(P_MODE, 0x01);
    CHECK_EQ(dma_channel_write(2, 0x55), DMA_NODATA);
}

/* Memory to device on channels 1 and 3, whole and split into fetch and count. */
static void
test_read(void)
{
    for (int i = 0; i < 8; i++) {
        test_ram[0xb1000 + i] = 0x10 + i;
        test_ram[0x32000 + i] = 0x20 + i;
    }

    program(1, 0xb1000, RD | 2, 0x03);
    CHECK_EQ(dma_mode(1) & 0x0c, 0x08);
    CHECK_EQ(dma_channel_readable(1), 1);
    CHECK_EQ(dma_channel_write(1, 0), DMA_NODATA);
    CHECK_EQ(dma_channel_read(1), 0x10);
    CHECK_EQ(dma_channel_read(1), 0x11);
    CHECK_EQ(dma_channel_read(1), 0x12 | DMA_OVER);
    CHECK_EQ(dma_channel_read(1), 0x13);
    CHECK_EQ(inb(P_STATUS), 0x02);

    /* Only the low four page bits exist. */
    program(3, 0xf32000, RD | 1, 0x09);
    CHECK_EQ(dma_channel_read_only(3), 0x20);
    CHECK_EQ(in16(P_COUNT(3)), RD | 1);
    CHECK_EQ(dma_channel_advance(3), 0);
    CHECK_EQ(dma_channel_advance(3), 0);
    CHECK_EQ(in16(P_COUNT(3)), RD | 0);
    CHECK_EQ(dma_channel_read_only(3), 0x21);
    CHECK_EQ(dma_channel_advance(3), 1);
    CHECK_EQ(inb(P_STATUS), 0x08);

    /* The page registers are write only. */
    for (uint16_t port = 0x80; port < 0x84; port++)
        CHECK_EQ(ports[port].inb == NULL, 1);
    CHECK_EQ(ports[0x80].outb == NULL, 1);
}

static void
test_verify(void)
{
    program(2, 0x12345, 1, 0x05);
    CHECK_EQ(dma_mode(2) & 0x0c, 0x00);
    CHECK_EQ(dma_channel_write(2, 0xaa), 0);
    CHECK_EQ(dma_channel_write(2, 0xaa), DMA_OVER);
    CHECK_EQ(dma_channel_read(2), DMA_VERIFY);
    CHECK_EQ(mem_accesses, 0);
    CHECK_EQ(in16(P_ADDR(2)), 0x2348);

    /* Rd and Wr together are not allowed. */
    program(2, 0x12345, RD | WR | 1, 0x05);
    CHECK_EQ(dma_channel_write(2, 0xaa), DMA_NODATA);
    CHECK_EQ(dma_channel_read(2), DMA_NODATA);
}

static void
test_tc_stop(void)
{
    program(1, 0x10000, RD | 0, 0x43);
    CHECK_EQ(dma_channel_read(1), DMA_OVER);
    CHECK_EQ(dma_channel_read(1), DMA_NODATA);

    /* The other channels stay on, until their own TC. */
    CHECK_EQ(dma_channel_read(0), DMA_OVER);
    CHECK_EQ(dma_channel_read(0), DMA_NODATA);
}

static void
test_auto_load(void)
{
    /* Writing channel 2 fills channel 3; TC STOP doesn't hold channel 2. */
    outb(P_MODE, 0xc0);
    outb(0x81, 0x04);
    out16(P_ADDR(2), 0x1000);
    out16(P_COUNT(2), WR | 1);
    CHECK_EQ(in16(P_ADDR(3)), 0x1000);
    CHECK_EQ(in16(P_COUNT(3)), WR | 1);
    outb(P_MODE, 0xc4);

    CHECK_EQ(dma_channel_write(2, 1), 0);
    CHECK_EQ(dma_channel_write(2, 2), DMA_OVER);
    CHECK_EQ(inb(P_STATUS), 0x14);
    CHECK_EQ(inb(P_STATUS), 0x10);

    /* The next block's parameters go to channel 3 alone. */
    out16(P_ADDR(3), 0x2000);
    CHECK_EQ(dma_channel_write(2, 3), 0);
    CHECK_EQ(test_ram[0x41000], 1);
    CHECK_EQ(test_ram[0x41001], 2);
    CHECK_EQ(test_ram[0x42000], 3);
    CHECK_EQ(inb(P_STATUS), 0x00);
    CHECK_EQ(dma_channel_write(2, 4), DMA_OVER);

    /* Leaving auto load drops the update. */
    outb(P_MODE, 0x04);
    CHECK_EQ(inb(P_STATUS), 0x04);
    CHECK_EQ(dma_channel_write(2, 5), 0);
    CHECK_EQ(test_ram[0x42002], 5);
}

static void
test_bad_channels(void)
{
    outb(P_MODE, 0x0f);
    for (int ch = -1; ch < 8; ch += 5) {
        CHECK_EQ(dma_channel_read(ch), DMA_NODATA);
        CHECK_EQ(dma_channel_write(ch, 0), DMA_NODATA);
        CHECK_EQ(dma_channel_advance(ch), 0);
        dma_set_drq(ch, 1);
        CHECK_EQ(dma_get_drq(ch), 0);
    }
}

int
main(void)
{
    static void (*const tests[])(void) = {
        test_bios_post, test_refresh, test_first_last, test_floppy_read,
        test_read, test_verify, test_tc_stop, test_auto_load, test_bad_channels
    };

    for (size_t i = 0; i < (sizeof(tests) / sizeof(tests[0])); i++) {
        start();
        tests[i]();
        stop();
    }

    if (failures)
        fprintf(stderr, "%i checks failed\n", failures);
    else
        printf("8257 DMA: all tests passed\n");

    return failures ? 1 : 0;
}
