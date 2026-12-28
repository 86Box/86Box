/* Tests for the 3C503 emulation, above all its interrupt lines. The driver and the
 * DP8390 it is built on are included directly, with the PIC, memory mappings
 * and the network replaced by stubs. */
#include "../../src/network/net_dp8390.c"
#include "../../src/network/net_3c503.c"

static int          level[16]; /* Where the card or the pull-up put each line. */
static int          edges[16]; /* The rising edges on it. */
static int          failures;
static int          ram_mapped;
static int          frames_sent;
static int          last_len;
static uint8_t      last_frame[2048];
static uint32_t     cfg_base = 0x300;
static uint32_t     cfg_bios = 0xcc000;
static int          cfg_mac  = 0x123456;
static threec503_t *nic;
static netcard_t    card;

#define CHECK(x)                                                          \
    do {                                                                  \
        if (!(x)) {                                                       \
            printf("%s:%d: check failed: %s\n", __func__, __LINE__, #x); \
            failures++;                                                   \
        }                                                                 \
    } while (0)

void
picint_common(uint16_t num, UNUSED(int lvl), int set, UNUSED(uint8_t *irq_state))
{
    for (int i = 0; i < 16; i++) {
        if (num & (1 << i)) {
            if (set && !level[i])
                edges[i]++;
            level[i] = set;
        }
    }
}

void *
device_add_inst(const device_t *dev, UNUSED(int inst))
{
    return dev->init(dev);
}

netcard_t *
network_attach(UNUSED(void *drv), UNUSED(uint8_t *mac), UNUSED(NETRXCB rx), UNUSED(NETSETLINKSTATE link))
{
    return &card;
}

void
network_tx(UNUSED(netcard_t *c), uint8_t *buf, int len)
{
    frames_sent++;
    last_len = len;
    memcpy(last_frame, buf, len);
}

/* clang-format off */
void netcard_close(UNUSED(netcard_t *c)) { }
void io_sethandler(UNUSED(uint16_t base), UNUSED(uint16_t size), UNUSED(uint8_t (*inb)(uint16_t, void *)), UNUSED(uint16_t (*inw)(uint16_t, void *)), UNUSED(uint32_t (*inl)(uint16_t, void *)), UNUSED(void (*outb)(uint16_t, uint8_t, void *)), UNUSED(void (*outw)(uint16_t, uint16_t, void *)), UNUSED(void (*outl)(uint16_t, uint32_t, void *)), UNUSED(void *priv)) { }
void mem_mapping_add(UNUSED(mem_mapping_t *m), UNUSED(uint32_t base), UNUSED(uint32_t size), UNUSED(uint8_t (*rb)(uint32_t, void *)), UNUSED(uint16_t (*rw)(uint32_t, void *)), UNUSED(uint32_t (*rl)(uint32_t, void *)), UNUSED(void (*wb)(uint32_t, uint8_t, void *)), UNUSED(void (*ww)(uint32_t, uint16_t, void *)), UNUSED(void (*wl)(uint32_t, uint32_t, void *)), UNUSED(uint8_t *exec), UNUSED(uint32_t flags), UNUSED(void *priv)) { ram_mapped = 1; }
void mem_mapping_disable(UNUSED(mem_mapping_t *m)) { ram_mapped = 0; }
void mem_mapping_enable(UNUSED(mem_mapping_t *m)) { ram_mapped = 1; }
uint8_t random_generate(void) { return 0xa5; }
int device_get_config_hex16(UNUSED(const char *s)) { return cfg_base; }
int device_get_config_hex20(UNUSED(const char *s)) { return cfg_bios; }
int device_get_config_mac(UNUSED(const char *s), UNUSED(int def)) { return cfg_mac; }
void device_set_config_mac(UNUSED(const char *s), int val) { cfg_mac = val; }
/* clang-format on */

/* The gate array, and the DP8390 behind the low registers. */
static void
ga(int reg, uint8_t val)
{
    threec503_nic_hi_write(cfg_base + 0x400 + reg, val, nic);
}

static uint8_t
ga_in(int reg)
{
    return threec503_nic_hi_read(cfg_base + 0x400 + reg, nic);
}

static void
dp(int reg, uint8_t val)
{
    threec503_nic_lo_write(cfg_base + reg, val, nic);
}

static uint8_t
dp_in(int reg)
{
    return threec503_nic_lo_read(cfg_base + reg, nic);
}

static void
power_on(void)
{
    /* Nothing drives the lines, so the pull-ups have them high. */
    for (int i = 0; i < 16; i++) {
        level[i] = 1;
        edges[i] = 0;
    }
    nic = threec503_nic_init(&threec503_device);
}

static void
start(void)
{
    power_on();
    ga(6, 0x03); /* Reset, */
    ga(6, 0x02); /* and let the DP8390 be seen. */
}

static void
stop(void)
{
    free(nic->dp8390->mem);
    free(nic->dp8390);
    threec503_nic_close(nic);
}

/* An interrupt of the DP8390, by a remote read of 0 bytes, or by its registers. */
static void
nic_irq(int on)
{
    threec503_nic_lo_write(0x300, 0x22, nic); /* Page 0. */
    if (on) {
        nic->dp8390->ISR.pkt_rx = 1;
        threec503_nic_lo_write(0x30f, 0x01, nic); /* IMR. */
    } else
        threec503_nic_lo_write(0x307, 0xff, nic); /* ISR. */
}

static void
test_select(void)
{
    static const int lines[4] = { 2, 3, 4, 5 };

    for (int i = 0; i < 4; i++) {
        start();
        for (int j = 0; j < 16; j++)
            CHECK(!edges[j] && level[j]);
        ga(8, 0x10 << i);
        CHECK(threec503_nic_hi_read(0x708, nic) == (0x10 << i));
        nic_irq(1);
        for (int j = 0; j < 16; j++)
            CHECK(edges[j] == (j == lines[i]));
        nic_irq(0);
        CHECK(!level[lines[i]]);
        CHECK(threec503_nic_hi_read(0x708, nic) == (0x10 << i));
        stop();
    }
}

static void
test_probe(void)
{
    /* What Linux looks for a free IRQ with. */
    start();
    ga(5, 0x49);
    ga(8, 0x80);
    CHECK(!level[5] && !edges[5]);
    ga(8, 0x00);
    CHECK(level[5] && (edges[5] == 1));
    CHECK(!edges[2] && !edges[3] && !edges[4]);
    stop();
}

static void
test_mask(void)
{
    start();
    ga(5, 0xc9);
    ga(8, 0x80);
    nic_irq(1);
    CHECK(!level[5]);
    ga(5, 0x49);
    CHECK(level[5] && (edges[5] == 1));
    ga(5, 0xc9);
    CHECK(!level[5]);
    nic_irq(0);
    ga(5, 0x49); /* Nothing is pending any more. */
    CHECK(!level[5] && (edges[5] == 1));
    stop();
}

static void
test_programmed_io(void)
{
    /* Data through the gate array leaves the choice of IRQ alone. */
    start();
    ga(8, 0x84);
    ga(6, 0x82);
    ga(9, 0x20);
    ga(10, 0x00);
    ga(14, 0x5a);
    ga(9, 0x20);
    ga(10, 0x00);
    CHECK(threec503_nic_hi_read(0x70e, nic) == 0x5a);
    CHECK(threec503_nic_hi_read(0x708, nic) == 0x84);
    nic_irq(1);
    CHECK(level[5]);
    stop();
}

/* The address goes from the page stop register to the page start register, as
 * the DP8390's does, so a frame that wraps in the ring is read in one go. */
static void
test_ring_wrap(void)
{
    static const struct {
        uint8_t  pstr;
        uint8_t  pspr;
        uint16_t from;
        uint16_t to; /* After 8 bytes. */
    } rings[] = {
        { 0x26, 0x40, 0x3ffc, 0x2604 },
        { 0x26, 0x40, 0x3ff8, 0x2600 },
        { 0x26, 0x40, 0x3ff0, 0x3ff8 },
        { 0x26, 0x40, 0x25fc, 0x2604 }, /* Into the ring. */
        { 0x2c, 0x38, 0x37fc, 0x2c04 },
        { 0x2c, 0x38, 0x38fc, 0x3904 }, /* After the ring. */
        { 0x00, 0x00, 0x27fc, 0x2804 }  /* As after a reset. */
    };

    for (size_t i = 0; i < (sizeof(rings) / sizeof(rings[0])); i++) {
        for (int out = 0; out < 2; out++) {
            uint16_t addr = rings[i].from;

            start();
            for (int j = 0; j < 0x2000; j++)
                nic->dp8390->mem[j] = (uint8_t) (j ^ (j >> 8));
            ga(0, rings[i].pstr);
            ga(1, rings[i].pspr);
            ga(9, rings[i].from >> 8);
            ga(10, rings[i].from & 0xff);
            ga(6, out ? 0xc2 : 0x82);
            for (int j = 0; j < 8; j++) {
                if (out) {
                    ga(14 + (j & 1), 0xa0 + j);
                    CHECK(nic->dp8390->mem[addr & 0x1fff] == (0xa0 + j));
                } else
                    CHECK(ga_in(14 + (j & 1)) == nic->dp8390->mem[addr & 0x1fff]);
                if (++addr == (rings[i].pspr << 8))
                    addr = rings[i].pstr << 8;
            }
            CHECK(addr == rings[i].to);
            CHECK((ga_in(9) == (rings[i].to >> 8)) && (ga_in(10) == (rings[i].to & 0xff)));
            ga(6, 0x02);
            stop();
        }
    }
}

/* A pending interrupt goes along when the driver picks another line. */
static void
test_move(void)
{
    start();
    ga(8, 0x20);
    nic_irq(1);
    CHECK(level[3] && (edges[3] == 1));
    ga(8, 0x80);
    CHECK(level[5] && (edges[5] == 0)); /* The pull-up had it high already. */
    CHECK(level[3] && (edges[3] == 1)); /* It has this one now. */
    nic_irq(0);
    CHECK(!level[5] && level[3]);

    /* Picking the same line again does nothing. */
    nic_irq(1);
    ga(8, 0x80);
    CHECK(level[5] && (edges[5] == 1));

    /* With no line, it waits for one. */
    ga(8, 0x00);
    nic_irq(0);
    nic_irq(1);
    CHECK((edges[2] == 0) && (edges[3] == 1) && (edges[4] == 0) && (edges[5] == 1));
    ga(8, 0x10);
    CHECK(level[2] && (threec503_nic_hi_read(0x708, nic) == 0x10));
    stop();
}

/* Two lines, or two DMA channels, can not be picked. */
static void
test_one_line(void)
{
    start();
    ga(8, 0x41);
    ga(8, 0x32);
    CHECK(ga_in(8) == 0x42);
    ga(8, 0x23);
    CHECK(ga_in(8) == 0x22);
    ga(8, 0x28); /* Bit 3 is not used. */
    CHECK(ga_in(8) == 0x22);
    nic_irq(1);
    CHECK((edges[3] == 1) && !edges[2] && !edges[5]);
    stop();
}

/* A reset lets go of the line and forgets the choice. */
static void
test_reset(void)
{
    for (int hard = 0; hard < 2; hard++) {
        start();
        ga(0, 0x26);
        ga(8, 0x80);
        ga(5, 0x49);
        CHECK(!level[5]);
        if (hard)
            threec503_reset(nic);
        else {
            ga(6, 0x03);
            CHECK(ga_in(6) == 0x0b);
        }
        CHECK(level[5]);
        CHECK((ga_in(0) == 0) && (ga_in(5) == 0) && (ga_in(8) == 0));
        ga(6, 0x02);
        edges[5] = 0;
        nic_irq(1);
        CHECK(!edges[2] && !edges[3] && !edges[4] && !edges[5]);
        stop();
    }
}

/* Frames through the DP8390, with their interrupts on the line picked. */
static void
test_frames(void)
{
    uint8_t buf[100];

    for (int i = 0; i < 100; i++)
        buf[i] = (uint8_t) i;
    start();
    memcpy(buf, nic->maclocal, 6);
    ga(5, 0x49);
    ga(8, 0x80);
    CHECK(ram_mapped);
    dp(0x00, 0x21); /* Page 0, stopped. */
    dp(0x0e, 0x48);
    dp(0x0c, 0x04); /* RCR: broadcasts. */
    dp(0x0d, 0x00);
    dp(0x01, 0x26); /* The receive ring. */
    dp(0x02, 0x40);
    dp(0x03, 0x26);
    dp(0x0f, 0x03);
    dp(0x00, 0x61); /* Page 1. */
    for (int i = 0; i < 6; i++) {
        dp(0x01 + i, buf[i]);
        CHECK(dp_in(0x01 + i) == buf[i]);
    }
    dp(0x07, 0x27);
    dp(0x00, 0x22);
    dp(0x07, 0xff);
    CHECK(!level[5]);

    CHECK(dp8390_rx(nic->dp8390, buf, 100));
    CHECK(level[5] && (edges[5] == 1));
    CHECK(dp_in(0x07) & 0x01);
    /* It is in the memory window, after its header. */
    for (int i = 6; i < 100; i++)
        CHECK(threec503_ram_read(0xcc000 + 0x700 + 4 + i, nic) == buf[i]);
    dp(0x07, 0x01);
    CHECK(!level[5]);

    for (int i = 0; i < 100; i++)
        threec503_ram_write(0xcc000 + i, buf[i], nic);
    dp(0x04, 0x20);
    dp(0x05, 100);
    dp(0x06, 0);
    dp(0x00, 0x26);
    CHECK((frames_sent == 1) && (last_len == 100) && !memcmp(last_frame, buf, 100));
    CHECK(level[5] && (edges[5] == 2) && (dp_in(0x07) & 0x02));
    dp(0x07, 0x02);
    CHECK(!level[5]);
    frames_sent = 0;
    stop();
}

/* The memory window has 8 KB of RAM in 16 KB. */
static void
test_window(void)
{
    start();
    ga(5, 0x49);
    CHECK(ram_mapped && (ga_in(5) == 0x49));
    threec503_ram_write(0xcc123, 0x5a, nic);
    CHECK(threec503_ram_read(0xcc123, nic) == 0x5a);
    threec503_ram_write(0xce123, 0xa5, nic);
    CHECK(threec503_ram_read(0xce123, nic) == 0xff);
    CHECK(threec503_ram_read(0xcc123, nic) == 0x5a);
    ga(5, 0x41);
    CHECK(!ram_mapped);
    ga(5, 0xc9);
    CHECK(ram_mapped);
    ga(5, 0x00);
    CHECK(!ram_mapped);
    stop();
}

/* From power-on or a reset, it is off until the driver turns it on. */
static void
test_window_off(void)
{
    power_on();
    CHECK(!ram_mapped && (ga_in(5) == 0x00));
    ga(5, 0x49);
    CHECK(ram_mapped && (ga_in(5) == 0x49));

    for (int machine = 0; machine < 2; machine++) {
        if (machine) {
            /* What device_reset_all() does. */
            if (threec503_device.reset)
                threec503_device.reset(nic);
        } else {
            ga(6, 0x03);
            CHECK(!ram_mapped && (ga_in(5) == 0x00));
            ga(6, 0x02);
        }
        CHECK(!ram_mapped && (ga_in(5) == 0x00));
        ga(5, 0x49);
        CHECK(ram_mapped && (ga_in(5) == 0x49));
    }
    stop();
}

static void
test_registers(void)
{
    static const struct {
        uint16_t base;
        uint8_t  bcfr;
    } bases[8] = {
        { 0x300, 0x80 }, { 0x310, 0x40 }, { 0x330, 0x20 }, { 0x350, 0x10 },
        { 0x250, 0x08 }, { 0x280, 0x04 }, { 0x2a0, 0x02 }, { 0x2e0, 0x01 }
    };
    static const struct {
        uint32_t addr;
        uint8_t  pcfr;
    } windows[4] = { { 0xdc000, 0x80 }, { 0xd8000, 0x40 }, { 0xcc000, 0x20 }, { 0xc8000, 0x10 } };

    /* What the jumpers are set to. */
    for (int i = 0; i < 8; i++) {
        cfg_base = bases[i].base;
        cfg_bios = windows[i % 4].addr;
        start();
        CHECK(ga_in(3) == bases[i].bcfr);
        CHECK(ga_in(4) == windows[i % 4].pcfr);
        stop();
    }
    cfg_base = 0x300;
    cfg_bios = 0xcc000;

    start();
    for (int i = 0; i < 3; i++) {
        ga(i, 0x26 + i);
        CHECK(ga_in(i) == (0x26 + i));
    }
    ga(9, 0x21);
    ga(10, 0x43);
    CHECK((ga_in(9) == 0x21) && (ga_in(10) == 0x43));
    ga(11, 0xf1);
    ga(12, 0x23);
    CHECK((ga_in(11) == 0xf1) && (ga_in(12) == 0x23));

    /* The data port only works during a transfer. */
    CHECK(!(ga_in(7) & 0x88));
    ga(14, 0x5a);
    CHECK((ga_in(14) == 0xff) && (ga_in(10) == 0x43));
    ga(6, 0x82);
    CHECK((ga_in(6) == 0x82) && ((ga_in(7) & 0x88) == 0x88));
    ga(6, 0x02);
    CHECK(!(ga_in(7) & 0x88));
    stop();
}

/* The vector pointer is a 20-bit address: its high 8 bits, its middle 8, and
 * its low 4 in the high half of the last register. */
static void
test_vector_pointer(void)
{
    static const uint8_t order[6][3] = {
        { 0, 1, 2 }, { 0, 2, 1 }, { 1, 0, 2 }, { 1, 2, 0 }, { 2, 0, 1 }, { 2, 1, 0 }
    };
    static const uint8_t vals[3][3] = { { 0x12, 0x34, 0x56 }, { 0xed, 0xcb, 0xa9 }, { 0x12, 0x34, 0x56 } };

    for (int i = 0; i < 6; i++) {
        uint8_t want[3] = { 0, 0, 0 };

        start();
        for (int j = 0; j < 9; j++) {
            int reg = order[i][j % 3];

            ga(11 + reg, vals[j / 3][reg]);
            want[reg] = vals[j / 3][reg] & ((reg == 2) ? 0xf0 : 0xff);
            for (int k = 0; k < 3; k++)
                CHECK(ga_in(11 + k) == want[k]);
        }
        CHECK(nic->regs.vptr == 0x12345);
        stop();
    }
}

/* The low registers are the DP8390's, or the address PROM's. */
static void
test_low_registers(void)
{
    start();
    for (int page = 0; page < 4; page++) {
        dp(0x00, 0x21 | (page << 6));
        CHECK((dp_in(0x00) >> 6) == page);
        if (page == 3) {
            dp(0x03, 0x55);
            CHECK(dp_in(0x03) == 0xff);
        } else {
            dp(0x0f, 0x00);
            dp_in(0x04);
        }
    }
    ga(6, 0x06);
    for (int i = 0; i < 6; i++)
        CHECK(dp_in(i) == nic->maclocal[i]);
    dp(0x00, 0x22); /* This does not reach the DP8390. */
    ga(6, 0x0a);
    CHECK(dp_in(0x0f) == nic->dp8390->macaddr[0x1f]);
    ga(6, 0x0e);
    CHECK(dp_in(0x00) == 0xff);
    ga(6, 0x02);
    CHECK(dp_in(0x00) == 0xe1);
    stop();
}

/* The PROM keeps the card's address, whatever the DP8390 was told to use, and
 * the DP8390 keeps that over a reset. */
static void
test_prom(void)
{
    static const uint8_t other[6] = { 0xaa, 0x00, 0x04, 0x00, 0x01, 0x04 };

    for (int machine = 0; machine < 2; machine++) {
        start();
        dp(0x00, 0x62); /* Page 1, started. */
        for (int i = 0; i < 6; i++)
            dp(0x01 + i, other[i]);
        if (machine) {
            if (threec503_device.reset)
                threec503_device.reset(nic);
            CHECK(ga_in(6) == 0x0a);
        } else
            ga(6, 0x03);
        ga(6, 0x02);
        CHECK(dp_in(0x00) == 0x21); /* Page 0, stopped. */
        ga(6, 0x06);
        for (int i = 0; i < 6; i++)
            CHECK(dp_in(i) == nic->maclocal[i]);
        ga(6, 0x02);
        dp(0x00, 0x61);
        for (int i = 0; i < 6; i++)
            CHECK(dp_in(0x01 + i) == other[i]);
        stop();
    }
}

/* A station address is made up if there is none in the settings. */
static void
test_made_address(void)
{
    static const uint8_t made[6] = { 0x02, 0x60, 0x8c, 0xa5, 0xa5, 0xa5 };

    cfg_mac = -1;
    start();
    CHECK(cfg_mac == 0xa5a5a5);
    CHECK(!memcmp(nic->dp8390->physaddr, made, 6));
    stop();
    cfg_mac = 0x123456;
}

int
main(void)
{
    test_select();
    test_probe();
    test_mask();
    test_programmed_io();
    test_ring_wrap();
    test_move();
    test_one_line();
    test_reset();
    test_frames();
    test_window();
    test_window_off();
    test_registers();
    test_vector_pointer();
    test_low_registers();
    test_prom();
    test_made_address();

    if (!failures)
        printf("All 3C503 tests passed\n");
    return !!failures;
}
