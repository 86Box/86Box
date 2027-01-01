/* Tests for the 3C503 emulation, above all its interrupt lines. The driver and the
 * DP8390 it is built on are included directly, with the PIC, the 8237, timers,
 * memory mappings and the network replaced by stubs. */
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

/* Only for the time that polling takes. */
CPU_DEFINE_TEST_STUB();
int         isa_cycles = 9;

/* The one timer, in a time of 1 tick per us. */
uint64_t           tsc;
uint64_t           TIMER_USEC = 1ULL << 32;
static pc_timer_t  no_timer;
static pc_timer_t *timer = &no_timer;
static int         timer_left; /* Not disabled since it was last started. */

void
timer_add(pc_timer_t *t, void (*callback)(void *priv), void *priv, UNUSED(int start_timer))
{
    timer           = t;
    timer->callback = callback;
    timer->priv     = priv;
}

void
timer_enable(pc_timer_t *t)
{
    CHECK((t == timer) && (t->ts_integer > tsc));
    t->flags |= TIMER_ENABLED;
    timer_left = 1;
}

void
timer_disable(pc_timer_t *t)
{
    CHECK(t == timer);
    t->flags &= ~TIMER_ENABLED;
    timer_left = 0;
}

/* An 8237, as far as a card can tell. It serves a channel only while that is
 * unmasked, has DRQ, and is set up for the direction asked for. */
#define TO_MEM  0x04 /* What the card writes. */
#define TO_CARD 0x08
#define DEMAND  0x00
#define SINGLE  0x40
#define BLOCK   0x80
#define AUTO    0x10
static struct {
    uint8_t  mode;
    int      masked;
    int      drq;
    int      drops; /* How often DRQ went off. */
    uint16_t addr;
    uint16_t count;
    uint16_t base_addr;
    uint16_t base_count;
    int      moved;
    int      tc;
} dmac[4];
static uint8_t sysram[0x10000];
static int     no_dmac;
static int     burst; /* Bytes since DRQ was last raised, */
static int     burst_max; /* and the most there were. */
static int     refused;

void
dma_set_drq(int ch, int set)
{
    CHECK((ch >= 1) && (ch <= 3));
    CHECK(dmac[ch].drq != set); /* It could be another device's. */
    dmac[ch].drq = set;
    if (set)
        burst = 0;
    else
        dmac[ch].drops++;
}

int
dma_mode(int ch)
{
    CHECK((ch >= 1) && (ch <= 3));
    return dmac[ch].mode;
}

static int
dmac_cycle(int ch, uint8_t *val, int type)
{
    int tc = 0;

    CHECK((ch >= 1) && (ch <= 3) && dmac[ch].drq);
    if (no_dmac || dmac[ch].masked || !dmac[ch].drq || ((dmac[ch].mode & 0x0c) != type)) {
        refused++;
        return DMA_NODATA;
    }
    if (type == TO_MEM)
        sysram[dmac[ch].addr] = *val;
    else
        *val = sysram[dmac[ch].addr];
    dmac[ch].addr++;
    dmac[ch].moved++;
    if (++burst > burst_max)
        burst_max = burst;
    if (dmac[ch].count-- == 0) {
        tc = DMA_OVER;
        dmac[ch].tc++;
        if (dmac[ch].mode & AUTO) {
            dmac[ch].addr  = dmac[ch].base_addr;
            dmac[ch].count = dmac[ch].base_count;
        } else
            dmac[ch].masked = 1;
    }
    return tc;
}

int
dma_channel_read(int ch)
{
    uint8_t val = 0;
    int     ret = dmac_cycle(ch, &val, TO_CARD);

    return (ret == DMA_NODATA) ? ret : (ret | val);
}

int
dma_channel_write(int ch, uint16_t val)
{
    uint8_t byte = (uint8_t) val;

    CHECK(val <= 0xff);
    return dmac_cycle(ch, &byte, TO_MEM);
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
    memset(dmac, 0, sizeof(dmac));
    for (int i = 0; i < 4; i++)
        dmac[i].masked = 1;
    refused = burst_max = 0;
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
    CHECK(!timer_left);
    timer = &no_timer;
    for (int i = 0; i < 4; i++)
        CHECK(!dmac[i].drq);
}

/* Let some time go by. */
static void
run(int us)
{
    const uint64_t end = tsc + us;

    while (timer_is_enabled(timer) && (timer->ts_integer <= end)) {
        tsc = timer->ts_integer;
        timer->flags &= ~TIMER_ENABLED;
        timer->callback(timer->priv);
    }
    tsc = end;
}

/* Until the 8237 is done, for at most a second. Returns the time taken. */
static int
run_to_tc(int ch)
{
    const uint64_t start = tsc;
    const int      tc    = dmac[ch].tc;

    while ((dmac[ch].tc == tc) && ((tsc - start) < 1000000))
        run(1);
    CHECK(dmac[ch].tc == (tc + 1));
    return (int) (tsc - start);
}

static void
dmac_program(int ch, uint8_t mode, uint16_t addr, int bytes)
{
    dmac[ch].mode  = mode | ch;
    dmac[ch].addr  = dmac[ch].base_addr  = addr;
    dmac[ch].count = dmac[ch].base_count = bytes - 1;
    dmac[ch].moved = dmac[ch].tc = dmac[ch].drops = 0;
}

static void
ga_addr(uint16_t addr)
{
    ga(9, addr >> 8);
    ga(10, addr & 0xff);
}

static uint16_t
ga_addr_in(void)
{
    return (ga_in(9) << 8) | ga_in(10);
}

/* As the drivers set the card up, with a DMA channel and an IRQ. */
static void
start_dma(int ch)
{
    start();
    for (int i = 0; i < 0x2000; i++)
        nic->dp8390->mem[i] = (uint8_t) ((i * 7) ^ (i >> 8));
    for (int i = 0; i < 0x10000; i++)
        sysram[i] = (uint8_t) ((i * 5) ^ (i >> 8) ^ 0x33);
    ga(0, 0x26);
    ga(1, 0x40);
    ga(2, 0x08);
    ga(5, 0x49);
    ga(8, 0x80 | (ch ? (1 << (ch - 1)) : 0));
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
    ga(8, 0x28); /* Bit 3 is not used, so this picks no DMA channel. */
    CHECK(ga_in(8) == 0x20);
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

/* Every channel, direction and mode, with the bytes around the data untouched. */
static void
test_dma(void)
{
    static const uint8_t modes[3] = { SINGLE, DEMAND, BLOCK };
    static const int     sizes[5] = { 1, 8, 13, 100, 1514 };
    static const uint8_t timers[5] = { 8, 4, 24, 0, 0xe8 };
    static const int     bursts[5] = { 8, 4, 24, 32, 8 };
    static uint8_t       mem[0x2000];
    static uint8_t       sys_was[0x10000];

    for (int i = 0; i < (3 * 2 * 3 * 5 * 5); i++) {
        const int     ch    = 1 + (i % 3);
        const int     out   = (i / 3) % 2;
        const uint8_t mode  = modes[(i / 6) % 3];
        const int     size  = sizes[(i / 18) % 5];
        const int     b     = (i / 90) % 5;
        const int     each  = (mode == SINGLE) ? 2 : 1;
        int           us;

        start_dma(ch);
        ga(2, timers[b]);
        memcpy(mem, nic->dp8390->mem, sizeof(mem));
        memcpy(sys_was, sysram, sizeof(sysram));
        dmac_program(ch, mode | (out ? TO_CARD : TO_MEM), 0x1234, size);
        dmac[ch].masked = 0;
        ga_addr(0x2100);
        CHECK(!dmac[ch].drq && !(ga_in(7) & 0xf8));
        ga(6, out ? 0xc2 : 0x82);
        CHECK(dmac[ch].drq && !dmac[ch].moved); /* It takes its time. */
        CHECK((ga_in(7) & 0xf8) == 0x88);
        us = run_to_tc(ch);
        CHECK((us >= (size * each)) && (us <= (((size + bursts[b]) * 2) + 2)));

        CHECK((dmac[ch].moved == size) && (dmac[ch].count == 0xffff));
        CHECK(burst_max == ((size < bursts[b]) ? size : bursts[b]));
        CHECK(dmac[ch].drops == (((size - 1) / bursts[b]) + 1));
        CHECK(!dmac[ch].drq);
        CHECK(ga_addr_in() == (0x2100 + size));
        CHECK((ga_in(7) & 0xf8) == 0x98);
        if (out)
            memcpy(&mem[0x100], &sys_was[0x1234], size);
        else
            memcpy(&sys_was[0x1234], &mem[0x100], size);
        CHECK(!memcmp(mem, nic->dp8390->mem, sizeof(mem)));
        CHECK(!memcmp(sysram, sys_was, sizeof(sysram)));

        /* It is over, until the start bit goes off and on. */
        dmac_program(ch, mode | (out ? TO_CARD : TO_MEM), 0x1234, size);
        dmac[ch].masked = 0;
        ga(6, out ? 0xc2 : 0x82);
        run(5000);
        CHECK(!dmac[ch].drq && !dmac[ch].moved && !refused);
        ga(6, 0x02);
        CHECK(!(ga_in(7) & 0xf8) && !dmac[ch].drq);
        ga(6, out ? 0xc2 : 0x82);
        run_to_tc(ch);
        CHECK(ga_addr_in() == (0x2100 + (2 * size)));
        for (int j = 1; j < 4; j++)
            CHECK((j == ch) || !dmac[j].moved);
        stop();
    }
}

/* What reading the status register costs the CPU. */
static int
status_time(void)
{
    cycles = 1000;
    ga_in(7);
    return 1000 - cycles;
}

/* A driver that polls for the end waits for the bus, but only during DMA. */
static void
test_dma_poll(void)
{
    start_dma(2);
    CHECK(status_time() == 0);
    ga_addr(0x2000);
    dmac_program(2, DEMAND | TO_MEM, 0x1000, 32);
    dmac[2].masked = 0;
    ga(6, 0x82);
    CHECK(status_time() == (16 * isa_cycles));
    run(20);
    CHECK(status_time() == (16 * isa_cycles));
    run_to_tc(2);
    CHECK(status_time() == 0);
    ga(6, 0x02);
    ga(8, 0x80);
    ga(6, 0x82); /* Programmed I/O. */
    CHECK(status_time() == 0);
    stop();
}

/* 3Com's diagnostics give 8 KB 10000 polls, however fast the CPU is. The loop
 * itself is taken to be free, which it nearly is on the fastest. */
static void
test_dma_poll_limit(void)
{
    static const struct {
        double mhz;
        int    isa_cycles;
    } cpus[] = {
        { 4.77, 1 }, { 25.0, 3 }, { 75.0, 9 }, { 800.0, 96 }
    };

    for (size_t i = 0; i < ((sizeof(cpus) / sizeof(cpus[0])) * 4); i++) {
        const int out   = i & 1;
        double    us    = 0.0;
        int       polls = 0;

        isa_cycles = cpus[i / 4].isa_cycles;
        start_dma(1);
        dmac_program(1, ((i & 2) ? SINGLE : DEMAND) | (out ? TO_CARD : TO_MEM), 0x1000, 0x2000);
        dmac[1].masked = 0;
        ga_addr(0x2000);
        ga(6, out ? 0xc2 : 0x82);
        while (!(ga_in(7) & 0x10) && (polls < 10000)) {
            us += status_time() / cpus[i / 4].mhz;
            run((int) us);
            us -= (int) us;
            polls++;
        }
        CHECK(polls < 10000);
        CHECK(!memcmp(&sysram[0x1000], nic->dp8390->mem, 0x2000));
        stop();
    }
    isa_cycles = 9;
}

/* The 8237 can be unmasked, or set up, after the card is started. */
static void
test_dma_late(void)
{
    start_dma(3);
    ga_addr(0x2000);
    ga(6, 0x82);
    run(1000);
    CHECK(dmac[3].drq && !dmac[3].drops && refused);
    CHECK((ga_in(7) & 0xf8) == 0x88);
    dmac_program(3, DEMAND | TO_MEM, 0x4000, 256);
    run(1000);
    CHECK(!dmac[3].moved && (ga_addr_in() == 0x2000));
    dmac[3].masked = 0;
    CHECK(run_to_tc(3) < 400);
    CHECK(!memcmp(&sysram[0x4000], nic->dp8390->mem, 256));

    /* Masked half way, it goes on where it was. */
    ga(6, 0x02);
    ga_addr(0x2300);
    dmac_program(3, DEMAND | TO_CARD, 0x5000, 200);
    dmac[3].masked = 0;
    ga(6, 0xc2);
    run(60);
    CHECK((dmac[3].moved > 0) && (dmac[3].moved < 100));
    dmac[3].masked = 1;
    run(1000);
    CHECK((dmac[3].moved < 100) && dmac[3].drq && !(ga_in(7) & 0x10));
    dmac[3].masked = 0;
    run_to_tc(3);
    CHECK(!memcmp(&nic->dp8390->mem[0x300], &sysram[0x5000], 200));
    stop();
}

/* An 8237 set up for the other direction, or none at all, moves nothing. */
static void
test_dma_refused(void)
{
    for (int i = 0; i < 3; i++) {
        start_dma(1);
        no_dmac = (i == 2);
        dmac_program(1, SINGLE | (i ? TO_MEM : TO_CARD), 0x1000, 16);
        dmac[1].masked = 0;
        ga_addr(0x2000);
        ga(6, i ? 0xc2 : 0x82);
        run(100000);
        CHECK(refused && !dmac[1].moved && !dmac[1].tc && (ga_addr_in() == 0x2000));
        CHECK((ga_in(7) & 0xf8) == 0x88);
        ga(6, 0x02);
        CHECK(!dmac[1].drq && !timer_is_enabled(timer));
        no_dmac = 0;
        stop();
    }
}

/* DRQ follows the channel picked, and stays off with none. */
static void
test_dma_channel(void)
{
    start_dma(0);
    for (int ch = 1; ch < 4; ch++) {
        dmac_program(ch, DEMAND | TO_MEM, 0x1000 * ch, 64);
        dmac[ch].masked = 0;
    }
    ga_addr(0x2000);
    ga(6, 0x82);
    run(1000);
    CHECK(!refused && !timer_is_enabled(timer) && (ga_addr_in() == 0x2000));
    ga(8, 0x81);
    CHECK(dmac[1].drq);
    run(20);
    CHECK(dmac[1].moved && (dmac[1].moved < 64));
    ga(8, 0x81); /* The same again changes nothing. */
    ga(8, 0x89); /* Nor does the bit that is not used. */
    CHECK(dmac[1].drq && (ga_in(8) == 0x81));
    ga(8, 0x88); /* On its own, no channel is picked. */
    CHECK(!dmac[1].drq && !timer_is_enabled(timer) && (ga_in(8) == 0x80));
    ga(8, 0x81);
    CHECK(dmac[1].drq);
    ga(8, 0x84);
    CHECK(!dmac[1].drq && dmac[3].drq && !dmac[2].drq);
    run(1000);
    CHECK((dmac[1].moved < 64) && (dmac[3].tc == 1) && !dmac[2].moved);
    CHECK(ga_addr_in() == (0x2000 + 64 + dmac[1].moved));
    ga(8, 0x82); /* That was the end of it, for any channel. */
    run(1000);
    CHECK(!dmac[2].drq && !dmac[2].moved);
    ga(6, 0x02);
    ga(6, 0x82);
    CHECK(dmac[2].drq);
    ga(8, 0x80);
    CHECK(!dmac[2].drq && !timer_is_enabled(timer));
    stop();
}

/* Stopped, reset or closed half way. What came from the bus is in the RAM. */
static void
test_dma_abort(void)
{
    static uint8_t mem[0x2000];

    for (int how = 0; how < 4; how++) {
        for (int out = 0; out < 2; out++) {
            int moved;

            start_dma(1);
            dmac_program(1, SINGLE | (out ? TO_CARD : TO_MEM), 0x1000, 1000);
            dmac[1].masked = 0;
            memcpy(mem, nic->dp8390->mem, sizeof(mem));
            ga(2, 0x05);
            ga_addr(0x2000);
            ga(6, out ? 0xc2 : 0x82);
            run(501);
            moved = dmac[1].moved;
            CHECK((moved > 100) && (moved < 400));
            if (how == 0) {
                ga(6, 0x02);
                CHECK(ga_addr_in() == (0x2000 + moved));
            } else if (how == 1) {
                ga(6, 0x03);
                CHECK(ga_in(6) == 0x0b);
            } else if (how == 2)
                threec503_device.reset(nic);
            if (how < 3) {
                CHECK(!dmac[1].drq && !timer_is_enabled(timer));
                CHECK(!(ga_in(7) & 0xf8));
                run(5000);
                CHECK((dmac[1].moved == moved) && !dmac[1].tc);
                if (!out)
                    CHECK(!memcmp(&sysram[0x1000], mem, moved));
                else if (how == 0) /* A reset of the DP8390 clears its RAM here. */
                    CHECK(!memcmp(nic->dp8390->mem, &sysram[0x1000], moved));
            }
            if (how == 0) {
                /* The 8237 is still set up, and the address was left alone. */
                ga(6, out ? 0xc2 : 0x82);
                run_to_tc(1);
                CHECK(!memcmp(nic->dp8390->mem, &sysram[0x1000], 1000));
            }
            stop(); /* This checks that DRQ is off. */
        }
    }

    /* A reset also forgets that the last transfer was over. */
    start_dma(1);
    dmac_program(1, SINGLE | TO_MEM, 0x1000, 8);
    dmac[1].masked = 0;
    ga(6, 0x82);
    run_to_tc(1);
    ga(6, 0x03);
    CHECK(!(ga_in(7) & 0xf8));
    ga(6, 0x02);
    ga(8, 0x01);
    ga(6, 0x82);
    CHECK(dmac[1].drq);
    stop();
}

/* A write to the status register clears terminal count, and nothing else. An
 * 8237 that starts over by itself does not start the card. */
static void
test_dma_status(void)
{
    start_dma(1);
    dmac_program(1, DEMAND | AUTO | TO_MEM, 0x1000, 32);
    dmac[1].masked = 0;
    ga_addr(0x2000);
    ga(6, 0x82);
    ga(7, 0x00);
    CHECK((ga_in(7) & 0xf8) == 0x88);
    run_to_tc(1);
    CHECK((ga_in(7) & 0xf8) == 0x98);
    ga(7, 0x00);
    CHECK((ga_in(7) & 0xf8) == 0x88);
    ga(8, 0x81); /* Picking the channel again does not start it over. */
    run(1000);
    CHECK((dmac[1].moved == 32) && !dmac[1].drq && (ga_addr_in() == 0x2020));
    ga(6, 0x02);
    CHECK(!(ga_in(7) & 0xf8));
    ga(6, 0x82);
    run_to_tc(1);
    CHECK((dmac[1].moved == 64) && (ga_addr_in() == 0x2040));
    stop();
}

/* A frame that wraps in the ring, and addresses with no RAM. */
static void
test_dma_wrap(void)
{
    static uint8_t mem[0x2000];

    for (int out = 0; out < 2; out++) {
        start_dma(1);
        dmac_program(1, DEMAND | (out ? TO_CARD : TO_MEM), 0x1000, 600);
        dmac[1].masked = 0;
        ga_addr(0x3f00);
        ga(6, out ? 0xc2 : 0x82);
        run_to_tc(1);
        CHECK(!memcmp(&sysram[0x1000], &nic->dp8390->mem[0x1f00], 256));
        CHECK(!memcmp(&sysram[0x1100], &nic->dp8390->mem[0x0600], 344));
        CHECK(ga_addr_in() == (0x2600 + 344));
        stop();

        start_dma(1);
        ga(1, 0x00);
        memcpy(mem, nic->dp8390->mem, sizeof(mem));
        dmac_program(1, DEMAND | (out ? TO_CARD : TO_MEM), 0x1000, 600);
        dmac[1].masked = 0;
        ga_addr(0x3f00);
        ga(6, out ? 0xc2 : 0x82);
        run_to_tc(1);
        CHECK(!memcmp(&sysram[0x1000], &nic->dp8390->mem[0x1f00], 256));
        CHECK(!memcmp(mem, nic->dp8390->mem, 0x1f00));
        if (!out)
            CHECK((sysram[0x1100] == 0xff) && (sysram[0x1257] == 0xff));
        CHECK(ga_addr_in() == 0x4158);
        stop();
    }
}

/* Programmed I/O works with a channel picked, and DMA goes on after it. */
static void
test_dma_programmed_io(void)
{
    start_dma(1);
    ga_addr(0x2000);
    ga(6, 0xc2);
    for (int i = 0; i < 16; i++) {
        ga(14 + (i & 1), 0x40 + i);
        run(2);
    }
    CHECK(refused && !dmac[1].moved && (ga_addr_in() == 0x2010));
    for (int i = 0; i < 16; i++)
        CHECK(nic->dp8390->mem[i] == (0x40 + i));
    dmac_program(1, DEMAND | TO_CARD, 0x1000, 32);
    dmac[1].masked = 0;
    run_to_tc(1);
    CHECK(!memcmp(&nic->dp8390->mem[0x10], &sysram[0x1000], 32));
    CHECK(nic->dp8390->mem[15] == 0x4f);
    ga(6, 0x02);
    ga_addr(0x2000);
    ga(6, 0x82);
    for (int i = 0; i < 48; i++)
        CHECK(ga_in(14) == nic->dp8390->mem[i]);
    CHECK(ga_addr_in() == 0x2030);
    stop();
}

/* Terminal count interrupts, unless GACFR masks that, until the status register
 * is written or the start bit cleared. */
static void
test_dma_irq(void)
{
    for (int how = 0; how < 3; how++) {
        start_dma(1);
        ga(5, 0x89); /* Only this one: not the DP8390's. */
        dmac_program(1, SINGLE | TO_MEM, 0x1000, 24);
        dmac[1].masked = 0;
        ga(6, 0x82);
        run(30);
        CHECK(dmac[1].moved && !level[5]);
        run_to_tc(1);
        CHECK(level[5] && (edges[5] == 1) && !edges[2] && !edges[3] && !edges[4]);
        CHECK((ga_in(7) & 0xf8) == 0x98); /* Reading that does not clear it. */
        CHECK(level[5]);
        ga(5, 0xc9);
        CHECK(!level[5]);
        ga(5, 0x89);
        CHECK(level[5] && (edges[5] == 2));
        if (how == 0)
            ga(7, 0xff);
        else if (how == 1)
            ga(6, 0x02);
        else {
            ga(8, 0x20); /* To another line. */
            CHECK(level[3] && level[5]);
            ga(6, 0x03);
            ga(6, 0x02);
            ga(5, 0x89);
            ga(8, 0x20);
            CHECK(!level[3]);
            ga(8, 0x80);
        }
        CHECK(!level[5]);
        stop();
    }

    /* Masked, it does not interrupt, and the DP8390 still does. */
    start_dma(1);
    dmac_program(1, SINGLE | TO_MEM, 0x1000, 24);
    dmac[1].masked = 0;
    ga(6, 0x82);
    run_to_tc(1);
    CHECK(!level[5] && !edges[5] && (ga_in(7) & 0x10));
    nic_irq(1);
    CHECK(level[5]);
    ga(5, 0x09); /* Both of them hold the line. */
    nic_irq(0);
    CHECK(level[5] && (edges[5] == 1));
    ga(7, 0x00);
    CHECK(!level[5]);
    stop();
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
    test_dma();
    test_dma_poll();
    test_dma_poll_limit();
    test_dma_late();
    test_dma_refused();
    test_dma_channel();
    test_dma_abort();
    test_dma_status();
    test_dma_wrap();
    test_dma_programmed_io();
    test_dma_irq();

    if (!failures)
        printf("All 3C503 tests passed\n");
    return !!failures;
}
