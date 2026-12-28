/* Tests for the CS8900A emulation. The driver and the timers are included
 * directly, with the CPU, bus, PIC and the network replaced by stubs. */
#ifndef USE_DYNAREC
#    define USE_DYNAREC
#endif
#include "../../src/network/net_cs8900.c"
#include "../../src/timer.c"
#include <math.h>

#define MHZ      25
#define NVR_FILE "net_cs8900_test_eeprom_cs8900a_1.nvr"

cpu_state_t cpu_state;
int         cpu_use_dynarec = 1;
uint64_t    tsc;
int         isa_cycles;

static int        cycles_late; /* What the running block has not added to tsc. */
static uint16_t   irqs;
static int        sent;
static int        closed;
static int        failures;
static cs8900_t  *nic;
static netcard_t  card;
static int        cfg_base = 0x300;
static int        cfg_irq  = 10;
static int        cfg_width    = 16;
static int        cfg_mac      = 0x123456;
static int        cfg_instance = 1;
static uint8_t    sent_data[RX_MAX];
static int        sent_len;
static pc_timer_t idle[2]; /* The emulator always has a timer running. */

/* The handlers of the I/O ports, a block of 16 each. */
static struct {
    uint16_t base;
    uint8_t (*inb)(uint16_t addr, void *priv);
    uint16_t (*inw)(uint16_t addr, void *priv);
    void (*outb)(uint16_t addr, uint8_t val, void *priv);
    void (*outw)(uint16_t addr, uint16_t val, void *priv);
    void *priv;
} ports[4];
static int      mappings;
static uint32_t window_base; /* the memory window, 0 = off */
static uint32_t window_size;
static uint16_t base8;       /* where the board decodes the card in 8-bit mode */

int             machine; /* 0 has a 16-bit bus, 1 an 8-bit one. */
const machine_t machines[] = {
    { .bus_flags = MACHINE_AT },
    { .bus_flags = MACHINE_PC }
};

#define CHECK(x)                                                          \
    do {                                                                  \
        if (!(x)) {                                                       \
            printf("%s:%d: check failed: %s\n", __func__, __LINE__, #x); \
            failures++;                                                   \
        }                                                                 \
    } while (0)

void
update_tsc(void)
{
    const int late = cycles_late;

    cycles_late = 0;
    if (late) {
        tsc += late;
        if (TIMER_VAL_LESS_THAN_VAL(timer_target, tsc))
            timer_process();
    }
}

void
picint_common(uint16_t num, UNUSED(int level), int set, UNUSED(uint8_t *irq_state))
{
    CHECK(num != 1);
    if (set)
        irqs |= num;
    else
        irqs &= ~num;
}

netcard_t *
network_attach(UNUSED(void *drv), UNUSED(uint8_t *mac), UNUSED(NETRXCB rx), UNUSED(NETSETLINKSTATE link))
{
    return &card;
}

/* clang-format off */
void network_tx(UNUSED(netcard_t *c), uint8_t *buf, int len) { sent++; sent_len = len; memcpy(sent_data, buf, len); }
void netcard_close(UNUSED(netcard_t *c)) { closed++; }
void fatal(const char *fmt, ...) { puts(fmt); abort(); }
void rivatimer_init(void) { }
void update_tsc_write(UNUSED(uint64_t new_tsc)) { }
void video_record_tsc_changed(UNUSED(uint64_t new_tsc)) { }
int machine_has_bus(int m, uintptr_t bus_flags) { return !!(machines[m].bus_flags & bus_flags); }
void mem_mapping_add(UNUSED(mem_mapping_t *m), UNUSED(uint32_t base), UNUSED(uint32_t size), UNUSED(uint8_t (*rb)(uint32_t, void *)), UNUSED(uint16_t (*rw)(uint32_t, void *)), UNUSED(uint32_t (*rl)(uint32_t, void *)), UNUSED(void (*wb)(uint32_t, uint8_t, void *)), UNUSED(void (*ww)(uint32_t, uint16_t, void *)), UNUSED(void (*wl)(uint32_t, uint32_t, void *)), UNUSED(uint8_t *exec), UNUSED(uint32_t flags), UNUSED(void *priv)) { mappings++; }
void mem_mapping_disable(UNUSED(mem_mapping_t *m)) { window_base = 0; }
void mem_mapping_set_addr(UNUSED(mem_mapping_t *m), uint32_t base, uint32_t size) { window_base = base; window_size = size; }
uint8_t random_generate(void) { return 0; }
int device_get_config_hex16(UNUSED(const char *s)) { return cfg_base; }
int device_get_config_int(const char *s) { return strcmp(s, "bus_width") ? cfg_irq : cfg_width; }
int device_get_config_mac(UNUSED(const char *s), UNUSED(int def)) { return cfg_mac; }
void device_set_config_mac(UNUSED(const char *s), UNUSED(int val)) { }
int device_get_instance(void) { return cfg_instance; }
/* clang-format on */

FILE *
nvr_fopen(char *str, char *mode)
{
    char name[128];

    snprintf(name, sizeof(name), "net_cs8900_test_%s", str);
    return fopen(name, mode);
}

void
io_handler(uint8_t set, uint16_t base, uint16_t size,
           uint8_t (*inb)(uint16_t addr, void *priv),
           uint16_t (*inw)(uint16_t addr, void *priv),
           UNUSED(uint32_t (*inl)(uint16_t addr, void *priv)),
           void (*outb)(uint16_t addr, uint8_t val, void *priv),
           void (*outw)(uint16_t addr, uint16_t val, void *priv),
           UNUSED(void (*outl)(uint16_t addr, uint32_t val, void *priv)),
           void *priv)
{
    CHECK(size == 0x10);
    for (int i = 0; i < 4; i++) {
        if (set ? !ports[i].base : ((ports[i].base == base) && (ports[i].inb == inb) && (ports[i].inw == inw) && (ports[i].priv == priv))) {
            ports[i].base = set ? base : 0;
            ports[i].inb  = inb;
            ports[i].inw  = inw;
            ports[i].outb = outb;
            ports[i].outw = outw;
            ports[i].priv = priv;
            return;
        }
    }
    CHECK(!"I/O handlers");
}

static void
idle_timer(void *priv)
{
    timer_on_auto((pc_timer_t *) priv, 900000.0);
}

static void
run(uint32_t usec)
{
    const uint64_t end = tsc + ((uint64_t) usec * MHZ);

    while (TIMER_VAL_LESS_THAN_VAL(timer_target, end)) {
        if (!TIMER_VAL_LESS_THAN_VAL(timer_target, tsc))
            tsc = timer_target;
        timer_process();
    }
    tsc = end;
}

/* The CPU's side of the bus. Like io.c, it makes two transfers of a word for a
   card that has no handler for it. */
uint8_t
inb(uint16_t port)
{
    for (int i = 0; i < 4; i++) {
        if (ports[i].base && (ports[i].base == (port & ~0xf)))
            return ports[i].inb(port, ports[i].priv);
    }
    return 0xff;
}

uint16_t
inw(uint16_t port)
{
    uint8_t low;

    for (int i = 0; i < 4; i++) {
        if (ports[i].base && (ports[i].base == (port & ~0xf)) && ports[i].inw)
            return ports[i].inw(port, ports[i].priv);
    }
    low = inb(port);
    return (uint16_t) (low | (inb(port + 1) << 8));
}

void
outb(uint16_t port, uint8_t val)
{
    for (int i = 0; i < 4; i++) {
        if (ports[i].base && (ports[i].base == (port & ~0xf)))
            ports[i].outb(port, val, ports[i].priv);
    }
}

void
outw(uint16_t port, uint16_t val)
{
    for (int i = 0; i < 4; i++) {
        if (ports[i].base && (ports[i].base == (port & ~0xf)) && ports[i].outw) {
            ports[i].outw(port, val, ports[i].priv);
            return;
        }
    }
    outb(port, (uint8_t) val);
    outb(port + 1, (uint8_t) (val >> 8));
}

static uint16_t
in(uint16_t port)
{
    return cs8900_readw(port, nic);
}

static void
out(uint16_t port, uint16_t val)
{
    cs8900_writew(port, val, nic);
}

static uint16_t
pp_in(uint16_t addr)
{
    out(PORT_PPPTR, addr);
    return in(PORT_PPDAT0);
}

static void
pp_out(uint16_t addr, uint16_t val)
{
    out(PORT_PPPTR, addr);
    out(PORT_PPDAT0, val);
}

static void
start_timers(void)
{
    TIMER_USEC  = (uint64_t) MHZ << 32;
    isa_cycles  = MHZ / 8;
    cycles_late = 0;
    irqs        = 0;
    sent        = 0;
    closed      = 0;
    timer_init();
    for (int i = 0; i < 2; i++) {
        timer_add(&idle[i], idle_timer, &idle[i], 0);
        timer_on_auto(&idle[i], 900000.0);
    }
    memset(ports, 0, sizeof(ports));
    mappings = 0;
}

static void
start(uint16_t rxctl, uint16_t rxcfg)
{
    start_timers();
    nic = cs8900_init(&cs8900a_device);
    run(RESET_USEC + 1);
    pp_out(PP_RXCTL, rxctl);
    pp_out(PP_RXCFG, rxcfg);
    pp_out(PP_BUSCTL, BUSCTL_ENABLEIRQ);
    pp_out(PP_LINECTL, LINECTL_RXON | LINECTL_TXON);
}

static void
stop(void)
{
    timer_close();
    cs8900_close(nic);
    CHECK(closed == 1);
}

/* A frame from the network, of which every byte but the address is tag. */
static int
frame(int len, uint8_t tag)
{
    static const uint8_t addr[6] = { 0x00, 0x60, 0x11, 0x12, 0x34, 0x56 };
    uint8_t              buf[RX_MAX];

    memset(buf, tag, sizeof(buf));
    memcpy(buf, addr, sizeof(addr));
    return cs8900_rx(nic, buf, len);
}

/* Read a frame through the data port, but for its last words, and return its tag. */
static uint8_t
drain(int leave)
{
    uint16_t len;
    uint16_t word = 0;

    in(PORT_DATA0);
    len = in(PORT_DATA0);
    for (int i = 0; i < (((len + 1) / 2) - leave); i++)
        word = in(PORT_DATA0);
    return (uint8_t) word;
}

static void
test_receive(void)
{
    start(0x0d00, 0x0100);
    CHECK(pp_in(PP_ID) == CHIP_ID);
    CHECK(frame(200, 0xa1));
    CHECK(!irqs);
    run(400);
    CHECK(irqs == (1 << 10));
    CHECK(in(PORT_ISQ) == 0x0504);
    CHECK(!irqs);
    CHECK(pp_in(PP_RXFRAME + 2) == 200);
    CHECK(drain(0) == 0xa1);
    CHECK(in(PORT_ISQ) == 0);
    CHECK(!nic->rx_count && !nic->ram_used);
    stop();
}

static void
test_transmit(void)
{
    start(0x0d00, 0x0100);
    pp_out(PP_TXCFG, TXE_OK);
    out(PORT_TXCMD, TXCMD_START);
    out(PORT_TXLEN, 100);
    CHECK(pp_in(PP_BUSST) & BUSST_RDY4TX);
    for (int i = 0; i < 50; i++)
        out(PORT_DATA0, 0x5555);
    run(90); /* It takes 124 byte times, with what goes around it: 99.2 us. */
    CHECK(!sent);
    run(10);
    CHECK((sent == 1) && irqs);
    CHECK(in(PORT_ISQ) == (TXE_OK | REG_TXEVENT));
    CHECK(!nic->ram_used);
    stop();
}

static void
test_arriving(void)
{
    /* The byte counter follows the frame. */
    start(0x0d00, 0x0100);
    frame(1000, 0xa1);
    run(6);
    CHECK(pp_in(PP_RXCOUNT) == 0);
    run(34); /* 50 byte times, of which 8 were the preamble */
    CHECK((pp_in(PP_RXCOUNT) >= 40) && (pp_in(PP_RXCOUNT) <= 42));
    run(400);
    CHECK((pp_in(PP_RXCOUNT) >= 540) && (pp_in(PP_RXCOUNT) <= 542));
    run(500);
    CHECK(pp_in(PP_RXCOUNT) == 1000);
    stop();
}

/* Timers that come due as the guest accesses the chip. */
static void
test_late_timer(void)
{
    for (int late = 0; late < 2; late++) {
        start(0x0d00, 0x0100);
        pp_out(PP_TXCFG, TXE_OK);
        /* Two frames and a transmit fill the buffer, so the third is lost. */
        frame(1514, 0xa1);
        run(1300);
        frame(500, 0xa2);
        run(1300);
        out(PORT_TXCMD, TXCMD_START);
        out(PORT_TXLEN, 1514);
        for (int i = 0; i < 757; i++)
            out(PORT_DATA0, 0x5555);
        frame(600, 0xa3);
        CHECK(nic->rx_miss == 1);
        frame(400, 0xa3);
        in(PORT_ISQ);
        drain(1);
        run((uint32_t) timer_get_remaining_us(&nic->tx_timer) - 1);
        /* The host reads the end of the first frame as the transmit ends. */
        cycles_late = late ? 100 : 0;
        in(PORT_DATA0);
        run(2000);
        CHECK(nic->rx_count == 2);
        CHECK(!nic->rx_active);
        CHECK(in(PORT_ISQ) == 0x0504);
        CHECK(drain(0) == 0xa2);
        CHECK(in(PORT_ISQ) == 0x0504);
        CHECK(drain(0) == 0xa3);
        frame(200, 0xa4);
        run(400);
        while (in(PORT_ISQ) == (TXE_OK | REG_TXEVENT))
            ;
        CHECK(drain(0) == 0xa4);

        /* A frame ends as the host reads of its start in the ISQ. */
        while (in(PORT_ISQ) != 0)
            ;
        CHECK(pp_in(PP_BUFEVENT) == (BUF_RXMISS | REG_BUFEVENT));
        run(100);
        pp_out(PP_BUFCFG, BUF_RXDEST);
        frame(60, 0xa5);
        run(20);
        CHECK(irqs);
        run((uint32_t) timer_get_remaining_us(&nic->rx_timer) - 1);
        cycles_late = late ? 100 : 0;
        CHECK(in(PORT_ISQ) == (late ? 0x0504 : (BUF_RXDEST | REG_BUFEVENT)));
        cycles_late = 0;
        stop();
    }
}

/* Frames that are rejected without an interrupt, between good ones. */
static void
test_rejected(void)
{
    start(0x0d00, 0x1100);
    frame(200, 0xa1);
    run(400);
    CHECK(in(PORT_ISQ) == 0x0504);
    for (int i = 0; i < 3; i++) {
        frame(1518, 0xee);
        run(1500);
    }
    frame(200, 0xc1);
    run(400);
    CHECK(drain(0) == 0xa1);
    CHECK(in(PORT_ISQ) == 0x0504);
    CHECK(drain(0) == 0xc1);
    CHECK(in(PORT_ISQ) == 0);
    /* Alone, one still shows in RxEvent, but not in the ISQ. */
    frame(1518, 0xee);
    run(1500);
    CHECK(!irqs && (in(PORT_ISQ) == 0));
    CHECK(pp_in(PP_RXEVENT) == (RXE_EXTRADATA | REG_RXEVENT));
    CHECK(pp_in(PP_RXEVENT) == REG_RXEVENT);
    /* One that did raise an interrupt is still reported once that is off. */
    frame(200, 0xa1);
    run(400);
    CHECK(in(PORT_ISQ) == 0x0504);
    pp_out(PP_RXCFG, 0x4100);
    frame(1518, 0xee);
    run(1500);
    frame(200, 0xc1);
    run(400);
    pp_out(PP_RXCFG, 0x0100);
    CHECK(drain(0) == 0xa1);
    CHECK(in(PORT_ISQ) == (RXE_EXTRADATA | REG_RXEVENT));
    CHECK(in(PORT_ISQ) == 0x0504);
    CHECK(drain(0) == 0xc1);
    CHECK(!nic->rx_count && !nic->ram_used);
    stop();
}

/* A driver that only polls RxStatus. */
static void
test_rx_status(void)
{
    start(0x0d00, 0x0100);
    CHECK(pp_in(PP_RXFRAME) == 0);
    frame(200, 0xa1);
    run(400);
    frame(100, 0xa2);
    run(400);
    CHECK(irqs);
    CHECK(pp_in(PP_RXFRAME) == 0x0504);
    CHECK(pp_in(PP_RXFRAME + 2) == 200);
    CHECK(drain(0) == 0xa1);
    CHECK(pp_in(PP_RXFRAME) == 0x0504);
    CHECK(pp_in(PP_RXFRAME + 2) == 100);
    CHECK(drain(0) == 0xa2);
    CHECK(pp_in(PP_RXFRAME) == 0);
    CHECK(!irqs && !nic->rx_count);
    stop();
}

static void
test_byte_reads(void)
{
    uint8_t buf[200];

    start(0x0d00, 0x0100);
    for (int i = 0; i < 200; i++)
        buf[i] = (uint8_t) i;
    memcpy(buf, nic->mac, 6);
    cs8900_rx(nic, buf, 200);
    run(400);
    in(PORT_ISQ);
    CHECK(cs8900_mem_readb(PP_RXFRAME + 4 + 6, nic) == 6);
    CHECK(cs8900_mem_readb(PP_RXFRAME + 4 + 23, nic) == 23);
    CHECK(cs8900_mem_readb(PP_RXFRAME + 4 + 40, nic) == 40);
    CHECK(cs8900_mem_readb(PP_RXFRAME + 4 + 41, nic) == 41);
    out(PORT_PPPTR, PP_IOBASE);
    cs8900_readb(PORT_PPDAT0, nic);
    out(PORT_PPPTR, PP_IA);
    CHECK(cs8900_readb(PORT_PPDAT0 + 1, nic) == 0x60);
    /* The two halves are of one read. */
    pp_out(PP_BUFCFG, BUF_SWINT);
    out(PORT_PPPTR, PP_ISQ);
    CHECK(cs8900_readb(PORT_ISQ, nic) == (BUF_SWINT | REG_BUFEVENT));
    CHECK(cs8900_readb(PORT_ISQ + 1, nic) == 0);
    stop();
}

/* Words at odd addresses of the memory window. */
static void
test_odd_words(void)
{
    uint8_t buf[200];

    start(0x0d00, 0x0100);
    for (int i = 0; i < 200; i++)
        buf[i] = (uint8_t) i;
    memcpy(buf, nic->mac, 6);
    cs8900_rx(nic, buf, 200);
    run(400);
    in(PORT_ISQ);
    CHECK(cs8900_mem_readw(PP_RXFRAME + 4 + 21, nic) == 0x1615);
    CHECK(cs8900_mem_readw(PP_IA + 1, nic) == 0x1160);
    /* A copy that starts with a byte gets it all, and ends the frame. */
    CHECK(cs8900_mem_readb(PP_RXFRAME + 4, nic) == buf[0]);
    for (int i = 1; i < 199; i += 2)
        CHECK(cs8900_mem_readw(PP_RXFRAME + 4 + i, nic) == (buf[i] | (buf[i + 1] << 8)));
    CHECK(cs8900_mem_readb(PP_RXFRAME + 4 + 199, nic) == 199);
    CHECK(!nic->rx_count && !nic->ram_used);

    out(PORT_TXCMD, TXCMD_START);
    out(PORT_TXLEN, 64);
    cs8900_mem_writeb(PP_TXFRAME, buf[10], nic);
    for (int i = 1; i < 63; i += 2)
        cs8900_mem_writew(PP_TXFRAME + i, (uint16_t) (buf[10 + i] | (buf[11 + i] << 8)), nic);
    cs8900_mem_writeb(PP_TXFRAME + 63, buf[73], nic);
    CHECK(!memcmp(nic->tx[nic->tx_head].data, &buf[10], 64));
    run(200);
    CHECK(sent == 1);
    stop();
}

static void
eeprom(uint16_t cmd, uint16_t data)
{
    pp_out(PP_EEDATA, data);
    pp_out(PP_EECMD, cmd);
    CHECK(pp_in(PP_SELFST) & SELFST_SIBUSY);
    run(EE_WRITE_USEC + 1);
    CHECK(!(pp_in(PP_SELFST) & SELFST_SIBUSY));
}

static void
test_eeprom(void)
{
    start(0x0d00, 0x0100);
    CHECK(pp_in(PP_SELFST) & SELFST_EEPROMOK);
    eeprom(0x0130, 0x1111);
    CHECK(nic->eeprom[0x30] == 0);
    eeprom(0x00f0, 0); /* Enable, */
    eeprom(0x0130, 0x2222);
    CHECK(nic->eeprom[0x30] == 0x2222);
    eeprom(0x0005, 0); /* and disable, which ignores the low bits. */
    eeprom(0x0130, 0x3333);
    CHECK(nic->eeprom[0x30] == 0x2222);
    stop();
}

static void
test_address_bits(void)
{
    uint8_t buf[60];

    memset(buf, 0xff, sizeof(buf));
    start(RXE_OK | RXCTL_PROMISC, 0);
    frame(200, 0xa1);
    run(400);
    CHECK(pp_in(PP_RXEVENT) == 0x0104);
    cs8900_rx(nic, buf, sizeof(buf));
    run(400);
    CHECK(pp_in(PP_RXEVENT) == 0x0104);
    pp_out(PP_RXCTL, 0x0d80);
    frame(200, 0xa1);
    run(400);
    CHECK(pp_in(PP_RXEVENT) == 0x0504);
    cs8900_rx(nic, buf, sizeof(buf));
    run(400);
    CHECK(pp_in(PP_RXEVENT) == 0x0904);
    stop();
}

static void
test_new_tsc(void)
{
    start(0x0d00, 0x0100);
    run(60000000);
    pp_out(PP_SELFCTL, SELFCTL_RESET);
    timer_set_new_tsc(0);
    CHECK(!(pp_in(PP_SELFST) & SELFST_INITD));
    run(RESET_USEC + 1);
    CHECK((pp_in(PP_SELFST) & (SELFST_INITD | SELFST_SIBUSY)) == SELFST_INITD);
    pp_out(PP_RXCTL, 0x0d00);
    pp_out(PP_LINECTL, LINECTL_RXON);
    frame(200, 0xa1);
    run(400);
    CHECK(pp_in(PP_RXEVENT) == 0x0504);
    stop();
}

static void
test_reset_rx_dma(void)
{
    start(0x0d00, 0x0100);
    frame(200, 0xa1);
    run(400);
    frame(1000, 0xa2);
    run(400);
    CHECK((nic->rx_count == 2) && nic->rx_active && irqs);
    pp_out(PP_BUSCTL, BUSCTL_ENABLEIRQ | BUSCTL_RESETRXDMA);
    CHECK(!nic->rx_count && !nic->rx_active && !nic->ram_used && !irqs);
    CHECK(pp_in(PP_BUSCTL) == (BUSCTL_ENABLEIRQ | 0x17));
    frame(200, 0xa3);
    run(400);
    CHECK(in(PORT_ISQ) == 0x0504);
    CHECK(drain(0) == 0xa3);
    stop();
}

/* An accepted frame that has its interrupt off, before ones that have it on. */
static void
test_no_interrupt(void)
{
    start(0x4d00, 0x0100);
    frame(1518, 0xee);
    run(1500);
    CHECK(!irqs && (nic->rx_count == 1));
    frame(200, 0xa1);
    run(400);
    CHECK(irqs);
    CHECK(in(PORT_ISQ) == 0x0504);
    CHECK(drain(0) == 0xa1);
    CHECK((in(PORT_ISQ) == 0) && !nic->rx_count && !nic->ram_used);
    /* They take up the buffer until the host learns of a later one. */
    for (int i = 0; i < 2; i++) {
        frame(1518, 0xee);
        run(1500);
    }
    frame(1514, 0xa2);
    run(1500);
    CHECK(!irqs && (nic->rx_count == 2) && (nic->rx_miss == 1));
    frame(200, 0xa2);
    run(400);
    CHECK(in(PORT_ISQ) == 0x0504);
    CHECK(drain(0) == 0xa2);
    CHECK((in(PORT_ISQ) == 0) && !nic->rx_count && !nic->ram_used);
    /* A host without interrupts gets them. */
    pp_out(PP_RXCFG, 0);
    for (int i = 0; i < 2; i++) {
        frame(1518, 0xe1 + i);
        run(1500);
    }
    frame(600, 0xa3);
    run(1500);
    CHECK(pp_in(PP_RXEVENT) == (RXE_EXTRADATA | REG_RXEVENT));
    CHECK(drain(0) == 0xe1);
    run(1500);
    CHECK(pp_in(PP_RXEVENT) == (RXE_EXTRADATA | REG_RXEVENT));
    CHECK(drain(0) == 0xe2);
    CHECK(pp_in(PP_RXEVENT) == 0x0504);
    CHECK(drain(0) == 0xa3);
    CHECK(!nic->rx_count && !nic->ram_used);
    stop();
}

/* The final byte count of a frame, with the next one behind it. */
static void
test_final_count(void)
{
    start(0x0d00, 0x0100);
    pp_out(PP_BUFCFG, BUF_RXDEST);
    frame(600, 0xa1);
    run(100);
    CHECK(in(PORT_ISQ) == (BUF_RXDEST | REG_BUFEVENT));
    CHECK((pp_in(PP_RXCOUNT) > 0) && (pp_in(PP_RXCOUNT) < 600));
    frame(300, 0xa2);
    run(500);
    CHECK((nic->rx_count == 2) && nic->rx_active);
    CHECK(pp_in(PP_RXCOUNT) == 600);
    CHECK(pp_in(PP_RXCOUNT) == 0);
    CHECK(pp_in(PP_RXEVENT) == 0x0504);
    CHECK((pp_in(PP_RXCOUNT) > 0) && (pp_in(PP_RXCOUNT) < 300));
    /* The next one is complete as well. */
    run(400);
    CHECK(drain(0) == 0xa1);
    CHECK(pp_in(PP_RXEVENT) == 0x0504);
    CHECK(pp_in(PP_RXCOUNT) == 300);
    CHECK(pp_in(PP_RXCOUNT) == 0);
    stop();
}

/* Polling RxStatus, after BufEvent was read as the first frame arrived. */
static void
test_poll_after_buf_event(void)
{
    start(0x0d00, 0);
    frame(600, 0xa0);
    run(100);
    CHECK(pp_in(PP_BUFEVENT) & (BUF_RXDEST | BUF_RX128));
    run(600);
    for (int i = 0; i < 10; i++) {
        CHECK(pp_in(PP_RXFRAME) == 0x0504);
        CHECK(drain(0) == 0xa0 + i);
        CHECK(pp_in(PP_RXFRAME) == 0);
        frame(600, 0xa1 + i);
        run(600);
    }
    CHECK(nic->rx_count == 1);
    stop();
}

static void
test_eeprom_file(void)
{
    start(0x0d00, 0x0100);
    eeprom(0x00f0, 0);
    eeprom(0x0130, 0x2222);
    stop();
    start(0x0d00, 0x0100);
    CHECK(nic->eeprom[0x30] == 0x2222);
    CHECK(pp_in(PP_SELFST) & SELFST_EEPROMOK);
    stop();
    /* A setting that is changed wins. */
    cfg_base = 0x320;
    start(0x0d00, 0x0100);
    CHECK((nic->eeprom[0x30] == 0) && (nic->io_base == 0x320));
    stop();
    cfg_base = 0x300;
    remove(NVR_FILE);
}

/* Settings that are not among the choices. */
static void
test_settings(void)
{
    cfg_base = 0x304;
    cfg_irq  = 40;
    start(0x0d00, 0x0100);
    CHECK((nic->io_base == 0x300) && (nic->eeprom[3] == 0));
    stop();
    start_timers();
    nic = cs8900_init(&tseth10_device);
    CHECK((nic->io_base == 0x300) && (nic->eeprom[3] == 2) && !nic->intrq_irq[3]);
    timer_close();
    cs8900_close(nic);
    cfg_irq = 7;
    start_timers();
    nic = cs8900_init(&tseth10_device);
    CHECK((nic->eeprom[3] == 3) && (nic->intrq_irq[3] == 7));
    timer_close();
    cs8900_close(nic);
    cfg_base = 0x300;
    cfg_irq  = 10;
}

/* A frame that ends while its interrupt is on is reported, even if that is
   turned off before the host reads the ISQ. Linux does so as it leaves
   promiscuous mode. One that is in already is reported once it is turned on. */
static void
test_interrupt_enable(void)
{
    start(0x4d00, RXE_EXTRADATA | RXE_OK);
    for (int i = 0; i < 2; i++) {
        frame(1518, 0xe1 + i);
        run(1500);
    }
    pp_out(PP_RXCTL, 0x0d00);
    pp_out(PP_RXCFG, RXE_OK);
    CHECK(irqs);
    CHECK(in(PORT_ISQ) == (RXE_EXTRADATA | REG_RXEVENT));
    CHECK(drain(0) == 0xe1);
    CHECK(in(PORT_ISQ) == (RXE_EXTRADATA | REG_RXEVENT));
    CHECK(drain(0) == 0xe2);
    CHECK((in(PORT_ISQ) == 0) && !irqs && !nic->ram_used);

    pp_out(PP_RXCFG, 0);
    frame(200, 0xa1);
    run(400);
    CHECK(!irqs);
    pp_out(PP_RXCFG, RXE_OK);
    CHECK(irqs && (in(PORT_ISQ) == 0x0504));
    CHECK(drain(0) == 0xa1);
    stop();
}

/* Frames that find no room are lost and counted, at the rate they arrive on
   the wire: 1230.4 us for one of 1514 bytes, with what goes around it. */
static void
test_buffer_full(void)
{
    start(0x0d00, 0x0100);
    for (int i = 0; i < 2; i++) {
        CHECK(frame(1514, 0xa1 + i));
        run(1300);
    }
    CHECK(!nic->rx_miss);
    CHECK(frame(1514, 0xb1));
    CHECK((nic->rx_miss == 1) && (nic->rx_count == 2));
    CHECK(frame(1514, 0xb2));
    CHECK(nic->wire_count == 1);
    run(1229);
    CHECK((nic->rx_miss == 1) && (nic->wire_count == 1));
    run(2);
    CHECK(nic->rx_miss == 2);
    run(1300);

    /* None of them waits for a host that is late, however many there are. */
    for (int i = 0; i < 298; i++) {
        CHECK(frame(1514, 0xb4));
        run(1300);
    }
    CHECK(nic->rx_miss == 300);
    CHECK(in(PORT_ISQ) == 0x0504);
    CHECK(drain(0) == 0xa1);
    CHECK((nic->rx_count == 1) && !nic->wire_count);

    /* There is room for one again, behind the one that was stored. */
    CHECK(frame(1514, 0xa3));
    run(1300);
    CHECK((nic->rx_count == 2) && (nic->rx_miss == 300));
    CHECK(in(PORT_ISQ) == 0x0504);
    CHECK(drain(0) == 0xa2);
    CHECK(in(PORT_ISQ) == 0x0504);
    CHECK(drain(0) == 0xa3);
    CHECK((in(PORT_ISQ) == 0) && !nic->ram_used);

    /* A frame that is lost does not hold up the next, which may fit. */
    for (int i = 0; i < 2; i++) {
        frame(1514, 0xa4);
        run(1300);
    }
    CHECK(frame(1514, 0xb5));
    CHECK(frame(200, 0xa5));
    run(1229);
    CHECK(nic->rx_count == 2);
    run(400);
    CHECK((nic->rx_count == 3) && (nic->rx_miss == 301));
    stop();
}

/* RxMiss, RxMISS, and its report as the count gets to 200h. */
static void
test_rx_miss(void)
{
    start(0x0d00, 0);
    for (int i = 0; i < 3; i++) {
        frame(1514, 0xa1);
        run(1300);
    }
    CHECK(!irqs);
    CHECK(pp_in(PP_BUFEVENT) == (BUF_RXMISS | REG_BUFEVENT));
    CHECK(pp_in(PP_RXMISS) == ((1 << 6) | REG_RXMISS));
    CHECK(pp_in(PP_RXMISS) == REG_RXMISS);

    pp_out(PP_BUFCFG, BUF_RXMISS);
    frame(1514, 0xa1);
    CHECK(irqs);
    CHECK(in(PORT_ISQ) == (BUF_RXMISS | REG_BUFEVENT));
    CHECK(!irqs && (in(PORT_ISQ) == 0));
    run(1300);
    CHECK(!irqs);

    /* It comes after the frames, which the host is told of first. */
    pp_out(PP_RXCFG, 0x0100);
    frame(1514, 0xa1);
    CHECK(in(PORT_ISQ) == 0x0504);
    CHECK(in(PORT_ISQ) == 0x0504);
    CHECK(in(PORT_ISQ) == (BUF_RXMISS | REG_BUFEVENT));
    CHECK(in(PORT_ISQ) == 0);
    drain(0);
    run(1300);

    pp_in(PP_RXMISS);
    pp_out(PP_RXCFG, 0);
    pp_out(PP_BUFCFG, BUF_MISSOVF);
    for (int i = 0; i < 2 + 0x1ff; i++) {
        frame(1514, 0xa1);
        run(1300);
    }
    CHECK(!irqs && (nic->rx_miss == 0x1ff));
    frame(1514, 0xa1);
    CHECK(irqs);
    CHECK(in(PORT_ISQ) == ((0x200 << 6) | REG_RXMISS));
    CHECK((in(PORT_ISQ) == 0) && !irqs);
    CHECK(pp_in(PP_RXMISS) == REG_RXMISS);

    /* The count comes after the event. */
    run(1300);
    nic->rx_miss = 0x1ff;
    pp_out(PP_BUFCFG, BUF_MISSOVF | BUF_RXMISS);
    CHECK(in(PORT_ISQ) == (BUF_RXMISS | REG_BUFEVENT));
    frame(1514, 0xa1);
    CHECK(in(PORT_ISQ) == (BUF_RXMISS | REG_BUFEVENT));
    CHECK(in(PORT_ISQ) == ((0x200 << 6) | REG_RXMISS));
    CHECK(in(PORT_ISQ) == 0);
    stop();
}

/* The interrupt pin is low until the null word is read, and for 1.6 us. */
static void
test_interrupt_pin(void)
{
    start(0x0d00, 0x0100);
    frame(200, 0xa1);
    run(400);
    CHECK(irqs && (in(PORT_ISQ) == 0x0504));
    CHECK(!irqs && (in(PORT_ISQ) == 0));
    pp_out(PP_BUFCFG, BUF_SWINT);
    CHECK(!irqs);
    run(1);
    CHECK(!irqs);
    run(1);
    CHECK(irqs);

    CHECK(in(PORT_ISQ) == (BUF_SWINT | REG_BUFEVENT));
    pp_out(PP_BUFCFG, BUF_SWINT);
    run(100);
    CHECK(!irqs);
    CHECK(in(PORT_ISQ) == (BUF_SWINT | REG_BUFEVENT));
    CHECK((in(PORT_ISQ) == 0) && !irqs);
    pp_out(PP_BUFCFG, BUF_SWINT);
    CHECK(irqs);
    stop();
}

/* Send a frame to the chip's own receiver, and return its RxEvent. */
static uint16_t
loop(uint16_t cmd, int len)
{
    out(PORT_TXCMD, TXCMD_START | cmd);
    out(PORT_TXLEN, (uint16_t) len);
    for (int i = 0; i < ((len + 1) / 2); i++)
        out(PORT_DATA0, 0x5554);
    run(1000);
    return pp_in(PP_RXEVENT);
}

/* Frames that are too short, damaged, or both. */
static void
test_loopback(void)
{
    start(RXCTL_PROMISC | RXE_STATUS, 0);
    pp_out(PP_TESTCTL, TESTCTL_FDX | TESTCTL_ENDECLOOP);
    CHECK((loop(0, 100) & RXE_STATUS) == RXE_OK);
    CHECK((loop(TXCMD_INHIBITCRC, 100) & RXE_STATUS) == RXE_CRCERROR);
    CHECK((loop(TXCMD_PADDIS, 40) & RXE_STATUS) == RXE_RUNT);
    CHECK((loop(TXCMD_PADDIS | TXCMD_INHIBITCRC, 40) & RXE_STATUS) == (RXE_RUNT | RXE_CRCERROR));
    CHECK(!sent);
    stop();
}

/* Whether a timer has this many microseconds to go. */
static int
due_in(pc_timer_t *timer, double usec)
{
    return fabs(((double) timer_get_remaining_u64(timer) / (double) TIMER_USEC) - usec) < 0.1;
}

/* Bid for a transmit frame and write bytes of it, a word at a time. */
static void
put(uint16_t cmd, int len, int bytes)
{
    out(PORT_TXCMD, cmd);
    out(PORT_TXLEN, (uint16_t) len);
    for (int i = 0; i < bytes; i += 2)
        out(PORT_DATA0, (uint16_t) ((uint8_t) (i * 3) | ((uint8_t) ((i + 1) * 3) << 8)));
}

static int
sent_is(int count, int len, int bytes)
{
    for (int i = 0; i < len; i++) {
        if (sent_data[i] != ((i < bytes) ? (uint8_t) (i * 3) : 0))
            return 0;
    }
    return (sent == count) && (sent_len == len);
}

/* A frame from the network to any address, with bytes that count by sevens. */
static int
frame_to(const uint8_t *addr, int len)
{
    uint8_t buf[RX_MAX + 10];

    for (int i = 0; i < len; i++)
        buf[i] = (i < 6) ? addr[i] : (uint8_t) (i * 7);
    return cs8900_rx(nic, buf, len);
}

/* Everything a chip-wide reset sets, for two chips to be the same. */
static int
same_state(const cs8900_t *a, const cs8900_t *b, int suspend)
{
    int same = 1;

#define SAME(x)                                                              \
    if (a->x != b->x) {                                                      \
        printf("%s after a reset: %d, not %d\n", #x, (int) a->x, (int) b->x); \
        same = 0;                                                            \
    }
    SAME(io_base) SAME(pp_ptr) SAME(read_latch_from) SAME(eeprom_ok) SAME(irq) SAME(servicing)
    SAME(buf_event) SAME(rx_miss) SAME(tx_col) SAME(rx_miss_ovf) SAME(tx_col_ovf) SAME(ram_used)
    SAME(rx_head) SAME(rx_count) SAME(rx_io_pos) SAME(rx_mem_pos) SAME(rx_active) SAME(rx_final)
    SAME(wire_head) SAME(wire_count) SAME(tx_head) SAME(tx_count) SAME(tx_bid) SAME(tx_ready) SAME(tx_bid_err)
    SAME(tx_loading) SAME(tx_active) SAME(tx_report_count)
    SAME(rx_timer.flags) SAME(tx_timer.flags) SAME(irq_timer.flags)
    if (!suspend) {
        SAME(suspended) SAME(eeprom_wen) SAME(si_timer.flags) SAME(reset_timer.flags)
        for (int i = 0; i < (int) sizeof(a->regs); i++)
            SAME(regs[i])
    }
#undef SAME
    return same;
}

/* A reset of the machine, one by the guest, and software suspend, while the
   chip is as busy as it gets. */
static void
test_reset_busy(void)
{
    static cs8900_t fresh;

    remove(NVR_FILE);
    start_timers();
    nic   = cs8900_init(&cs8900a_device);
    fresh = *nic;
    stop();

    for (int how = 0; how < 3; how++) {
        start(0x0d00, 0x0100);
        pp_out(PP_INTNUM, 0);
        /* An EEPROM that can be written, and one that is busy. */
        pp_out(PP_EECMD, 0x00f0);
        run(20);
        pp_out(PP_EECMD, 0x0130);
        CHECK(nic->eeprom_wen && timer_is_enabled(&nic->si_timer));
        /* The head of the queues is not at their start. */
        frame(60, 0xa0);
        put(0x00c0, 60, 60);
        run(200);
        CHECK(in(PORT_ISQ) == 0x0504);
        drain(0);
        CHECK(in(PORT_ISQ) == 0);
        /* One frame partly read, one waiting, one arriving and one behind it. */
        frame(500, 0xa1);
        run(500);
        frame(300, 0xa2);
        run(300);
        CHECK(in(PORT_ISQ) == 0x0504);
        in(PORT_DATA0);
        in(PORT_DATA0);
        in(PORT_DATA0);
        pp_in(PP_RXFRAME + 4);
        pp_in(PP_RXCOUNT);
        frame(1000, 0xa3);
        frame(100, 0xa4);
        CHECK((nic->rx_count == 3) && nic->rx_active && nic->wire_count && nic->rx_head);
        CHECK(nic->rx_io_pos && nic->rx_mem_pos && nic->servicing);
        /* One being sent, one half written, and a bid or two. */
        pp_out(PP_TXCFG, TXE_OK);
        put(0x00c0, 1000, 1000);
        put(0x0000, 100, 100);
        put(0x00c0, 900, (how == 1) ? 0 : 20);
        CHECK(nic->tx_active && nic->tx_head && (nic->tx_count == ((how == 1) ? 2 : 3)));
        CHECK((how == 1) ? nic->tx_ready : nic->tx_loading);
        if (how == 2) {
            out(PORT_TXLEN, 1514);
            CHECK(nic->tx_bid);
        }
        CHECK(nic->tx_report_count);
        CHECK(timer_is_enabled(&nic->rx_timer) && timer_is_enabled(&nic->tx_timer));
        /* What takes long to get to. */
        nic->rx_miss = nic->tx_col = 0x210;
        nic->rx_miss_ovf = nic->tx_col_ovf = nic->tx_bid_err = 1;
        nic->buf_event = BUF_RXMISS;
        nic->rx_final  = 100;
        timer_on_auto(&nic->irq_timer, INTRQ_LOW_USEC);
        cs8900_readb(PORT_PPDAT0, nic);
        CHECK(nic->read_latch_from != LATCH_NONE);
        nic->irq = 10;
        irqs     = 1 << 10;

        if (how == 0)
            cs8900_reset(nic);
        else
            pp_out(PP_SELFCTL, (how == 1) ? (0x8000 | SELFCTL_RESET) : (0x8000 | SELFCTL_SUSPEND));
        CHECK(same_state(nic, &fresh, how == 2));
        CHECK(!irqs);
        if (how == 2) {
            /* The I/O base and SelfCTL stay, and nothing else does. */
            CHECK(nic->suspended && !timer_is_enabled(&nic->reset_timer) && !timer_is_enabled(&nic->si_timer));
            CHECK(cs8900_reg(nic, PP_IOBASE) == 0x0300);
            CHECK(cs8900_reg(nic, PP_SELFCTL) == (0x8000 | SELFCTL_SUSPEND | 0x15));
            CHECK((cs8900_reg(nic, PP_RXCTL) == 0x0005) && (cs8900_reg(nic, PP_IA) == 0));
            CHECK(frame(100, 0xa5) && !nic->wire_count);
            CHECK((in(PORT_PPPTR) == 0xffff) && (cs8900_readb(PORT_DATA0, nic) == 0xff));
            CHECK((cs8900_mem_readw(0, nic) == 0xffff) && (cs8900_mem_readb(1, nic) == 0xff));
            cs8900_mem_writew(PP_RXCTL, 0x0d00, nic);
            cs8900_mem_writeb(PP_RXCTL, 0x0d, nic);
            cs8900_mem_writeb(PP_RXCTL + 1, 0x0d, nic);
            CHECK(nic->suspended && (cs8900_reg(nic, PP_RXCTL) == 0x0005));
            /* A write to the ports ends it, and does nothing else. */
            nic->eeprom_wen = 1;
            cs8900_writeb(PORT_PPPTR, 0x12, nic);
            CHECK(same_state(nic, &fresh, 0));
            pp_out(PP_SELFCTL, SELFCTL_SUSPEND);
            out(PORT_PPPTR, 0x0158);
            CHECK(same_state(nic, &fresh, 0));
        }

        /* It takes no frames until it is ready, and then it works. */
        CHECK(pp_in(PP_SELFST) == 0x1716);
        pp_out(PP_RXCTL, 0x0d00);
        pp_out(PP_LINECTL, LINECTL_RXON | LINECTL_TXON);
        CHECK(frame(100, 0xa5) && !nic->wire_count && !nic->rx_count);
        run(RESET_USEC - 100);
        CHECK(pp_in(PP_SELFST) == 0x1716);
        run(101);
        CHECK(pp_in(PP_SELFST) == 0x1696);
        sent = 0;
        frame(100, 0xa6);
        put(0x00c0, 200, 200);
        run(300);
        CHECK(pp_in(PP_RXEVENT) == 0x0504);
        CHECK(drain(0) == 0xa6);
        CHECK(sent_is(1, 200, 200) && !nic->ram_used);
        CHECK((pp_in(PP_TXEVENT) == (TXE_OK | REG_TXEVENT)) && (pp_in(PP_BUFEVENT) == REG_BUFEVENT));
        stop();
    }

    /* One that is running a bus cycle's worth of timers only starts them once. */
    start(0x0d00, 0x0100);
    pp_out(PP_SELFCTL, SELFCTL_SUSPEND);
    cs8900_reset(nic);
    CHECK(!nic->suspended && (nic->io_base == 0x300));
    stop();
}

/* What of a register can be written. */
static void
test_register_bits(void)
{
    static const uint16_t writable[][2] = {
        { PP_INTNUM,  0xffff }, { PP_DMACH,    0xffff }, { PP_MEMBASE, 0xffff }, { PP_MEMBASE + 2, 0xffff },
        { 0x030,      0xffff }, { 0x032,       0xffff }, { 0x034,      0xffff }, { 0x036,          0xffff },
        { PP_EEDATA,  0xffff }, { PP_RXCFG,    0xff83 }, { PP_RXCTL,   0xffc5 }, { PP_TXCFG,       0xffc7 },
        { PP_BUFCFG,  0xff8b }, { PP_LINECTL,  0xffd3 }, { PP_BUSCTL,  0xff97 }, { PP_TESTCTL,     0xffd9 },
        { PP_LAF,     0xffff }, { PP_LAF + 2,  0xffff }, { PP_LAF + 4, 0xffff }, { PP_LAF + 6,     0xffff },
        { PP_IA,      0xffff }, { PP_IA + 2,   0xffff }, { PP_IA + 4,  0xffff }
    };
    uint8_t was[sizeof(nic->regs)];

    for (uint16_t addr = 0; addr < 0x1000; addr += 2) {
        uint16_t want = 0;

        if ((addr == PP_IOBASE) || (addr == PP_EECMD) || (addr == PP_SELFCTL) || (addr == PP_TXCMD))
            continue;
        if (!(addr & 0xff) || (addr == PP_INTNUM)) {
            if (addr)
                stop();
            start(0, 0);
        }
        memcpy(was, nic->regs, sizeof(was));
        pp_out(addr, 0xffff);
        for (size_t i = 0; i < (sizeof(writable) / sizeof(writable[0])); i++) {
            if (writable[i][0] == addr) {
                want = writable[i][1];
                CHECK((nic->regs[addr] | (nic->regs[addr + 1] << 8)) == want);
                memcpy(&was[addr], &nic->regs[addr], 2);
            }
        }
        CHECK(!memcmp(was, nic->regs, sizeof(was)));
    }
    stop();

    start(0, 0);
    CHECK((pp_in(PP_DMACH) == 3) && (pp_in(PP_TXCMD_RO) == 0x09) && (pp_in(PP_TDR) == 0x1c));
    CHECK((pp_in(0x15e) == 0) && (pp_in(0x160) == 0) && (pp_in(0x3fe) == 0) && (pp_in(0xfff) == 0));
    CHECK((pp_in(PP_TXCMD) == 0) && (pp_in(PP_TXLEN) == 0) && (in(PORT_TXCMD) == 0xffff) && (in(PORT_TXLEN) == 0xffff));
    pp_out(PP_EECMD, 0xfa05);
    CHECK(pp_in(PP_EECMD) == 0x0205);
    out(PORT_PPPTR, 0xf123);
    CHECK(in(PORT_PPPTR) == 0xb123);

    /* An event stays when software asks for an interrupt, */
    nic->buf_event = BUF_RXMISS;
    pp_out(PP_BUFCFG, BUF_SWINT | BUF_RXMISS);
    CHECK((pp_in(PP_BUFCFG) == (BUF_RXMISS | 0x0b)) && irqs);
    CHECK(pp_in(PP_BUFEVENT) == (BUF_SWINT | BUF_RXMISS | REG_BUFEVENT));
    CHECK(!irqs);
    /* which goes to another line once it is told to, or to none. */
    pp_out(PP_BUFCFG, BUF_SWINT);
    pp_out(PP_INTNUM, 3);
    CHECK(irqs == (1 << 5));
    pp_out(PP_INTNUM, 4);
    CHECK(!irqs);
    stop();
}

/* The hash filter. The data sheet gives the index of two addresses (table 25,
   note 6); the others were worked out with another CRC program. */
static void
test_hash_filter(void)
{
    static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    static const uint8_t same[6]  = { 0x03, 0x00, 0x00, 0x00, 0x00, 0x01 };
    static const uint8_t multi[6] = { 0x01, 0x00, 0x5e, 0x00, 0x00, 0x01 };
    static const uint8_t uni[6]   = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x09 };
    static const struct {
        const uint8_t *addr;
        uint8_t        index; /* the filter bit that is set */
        uint16_t       ctl;
        uint16_t       event; /* 0 for a frame that is passed over */
    } tests[] = {
        { same,  47,          RXCTL_MULTICAST,                                                      0xbf04 },
        { multi, 54,  RXCTL_MULTICAST,                                                      (54 << 10) | 0x0304 },
        { multi, 54,  RXCTL_IAHASH | RXCTL_INDIV | RXCTL_BROADCAST,                         0 },
        { multi, 54,  RXCTL_PROMISC,                                                        (54 << 10) | 0x0304 },
        { multi, 47,          RXCTL_MULTICAST,                                                      0 },
        { multi, 47,          RXCTL_PROMISC,                                                        0x0104 },
        { uni,   30,    RXCTL_IAHASH,                                                         (30 << 10) | 0x0344 },
        { uni,   47,          RXCTL_IAHASH,                                                         0 },
        { uni,   30,    RXCTL_MULTICAST | RXCTL_INDIV,                                        0 },
        { bcast, 47,          RXCTL_BROADCAST,                                                      0x0904 },
        { bcast, 47,          RXCTL_MULTICAST,                                                      0x0104 },
        { bcast, 46,          RXCTL_MULTICAST | RXCTL_INDIV,                                        0 },
        { bcast, 47,          RXCTL_IAHASH | RXCTL_MULTICAST | RXCTL_INDIV | RXCTL_BROADCAST,       0x0b04 },
        { bcast, 46,          RXCTL_IAHASH | RXCTL_MULTICAST | RXCTL_INDIV | RXCTL_BROADCAST,       0x0904 },
        { bcast, 47,          RXCTL_MULTICAST | RXCTL_INDIV | RXCTL_BROADCAST,                      0x0904 },
        { bcast, 47,          RXCTL_IAHASH | RXCTL_MULTICAST | RXCTL_INDIV | RXCTL_BROADCAST | 0x4000, 0x0904 }
    };

    for (size_t i = 0; i < (sizeof(tests) / sizeof(tests[0])); i++) {
        start(RXE_OK | tests[i].ctl, 0);
        pp_out(PP_LAF + ((tests[i].index >> 4) << 1), (uint16_t) (1 << (tests[i].index & 0x0f)));
        CHECK(frame_to(tests[i].addr, 100));
        run(200);
        CHECK(pp_in(PP_RXEVENT) == (tests[i].event ? tests[i].event : REG_RXEVENT));
        CHECK(!nic->rx_miss && !nic->wire_count);
        stop();
    }
}

/* What gets as far as the receiver. */
static void
test_not_listening(void)
{
    static const uint8_t addr[6] = { 0x00, 0x60, 0x11, 0x12, 0x34, 0x56 };
    uint8_t              buf[ETH_MIN];

    for (int i = 0; i < 7; i++) {
        start(RXE_OK | RXCTL_PROMISC, 0);
        switch (i) {
            case 0:
                pp_out(PP_LINECTL, LINECTL_TXON);
                break;
            case 1:
                cs8900_set_link_state(nic, NET_LINK_DOWN);
                break;
            case 2:
                pp_out(PP_LINECTL, LINECTL_RXON | LINECTL_AUIONLY);
                break;
            case 3:
                pp_out(PP_LINECTL, LINECTL_RXON | LINECTL_AUTO);
                cs8900_set_link_state(nic, NET_LINK_TEMP_DOWN);
                break;
            case 4:
                pp_out(PP_TESTCTL, TESTCTL_ENDECLOOP);
                break;
            case 5: /* 13 bytes is not a frame. */
                break;
            default: /* Automatic selection takes 10BASE-T while it has a link. */
                pp_out(PP_LINECTL, LINECTL_RXON | LINECTL_AUTO);
                break;
        }
        CHECK(frame_to(addr, (i == 5) ? 13 : 14));
        CHECK(nic->rx_count == (i == 6));
        run(200);
        CHECK(pp_in(PP_RXEVENT) == ((i == 6) ? 0x0104 : REG_RXEVENT));
        stop();
    }

    /* Short frames were padded by their sender. */
    start(0x0d00, 0);
    for (int len = 14; len <= 61; len++) {
        frame_to(addr, len);
        run(200);
        CHECK(pp_in(PP_RXEVENT) == 0x0504);
        in(PORT_DATA0);
        CHECK(in(PORT_DATA0) == ((len > ETH_MIN) ? len : ETH_MIN));
        for (int i = 0; i < ETH_MIN; i += 2) {
            buf[0] = (uint8_t) in(PORT_DATA0);
            CHECK(buf[0] == ((i >= len) ? 0 : ((i < 6) ? addr[i] : (uint8_t) (i * 7))));
        }
        if (len > ETH_MIN) /* the last word is filled up with a zero */
            CHECK(in(PORT_DATA0) == (uint8_t) (60 * 7));
        CHECK(!nic->ram_used);
    }

    /* The receiver is turned off as a frame arrives, with another behind it. */
    frame_to(addr, 100);
    frame_to(addr, 200);
    CHECK((nic->wire_count == 1) && (nic->wire[nic->wire_head].len == 200));
    pp_out(PP_LINECTL, LINECTL_TXON);
    run(1000);
    CHECK((nic->rx_count == 1) && !nic->wire_count && (pp_in(PP_RXEVENT) == 0x0504));
    stop();
}

/* The core hands over up to 16 frames at once. They come in one after another,
   in the time that each takes on the wire. */
static void
test_wire_queue(void)
{
    static const uint8_t other[6] = { 0x00, 0x60, 0x11, 0x12, 0x34, 0x57 };
    static const int     lens[4]  = { 60, 61, 125, 300 };
    double               due      = 0.0;
    uint32_t             now      = 0;
    int                  taken    = 0;
    int                  got      = 0;

    /* One is coming in, 16 wait, and the core has to keep the next. */
    start(0x0d00, RXE_OK);
    for (int round = 0; round < 3; round++) {
        while (frame(60, (uint8_t) taken))
            taken++;
        CHECK((taken == ((round + 1) * (WIRE_QUEUE + 1))) && (nic->wire_count == WIRE_QUEUE));
        for (int i = 0; i <= WIRE_QUEUE; i++) {
            /* 8 + 60 + 4 bytes are 57.6 us, and the gap is 9.6 us. */
            run(58);
            CHECK(irqs && (nic->rx_count == 1) && nic->rx[nic->rx_head].complete);
            CHECK(in(PORT_ISQ) == 0x0504);
            CHECK(nic->rx[nic->rx_head].data[6] == (uint8_t) got);
            got++;
            pp_out(PP_RXCFG, RXCFG_SKIP_1 | RXE_OK);
            CHECK((in(PORT_ISQ) == 0) && !nic->rx_count);
            run((i % 5) ? 9 : 10);
        }
        run(200);
        CHECK(!nic->wire_count && !nic->rx_count && !timer_is_enabled(&nic->rx_timer));
    }
    CHECK((got == taken) && !nic->rx_miss);
    stop();

    /* There is no gap between them while more wait, whatever their length. */
    start(0x0d00, RXE_OK);
    taken = got = 0;
    while (got < 200) {
        while ((taken < 200) && frame(lens[taken & 3], (uint8_t) taken))
            taken++;
        run(1);
        now++;
        if (!irqs)
            continue;
        CHECK(in(PORT_ISQ) == 0x0504);
        due += (8 + lens[got & 3] + 4) * 0.8;
        CHECK((now >= (due - 1.0)) && (now <= (due + 1.0)));
        due += 12 * 0.8;
        CHECK((nic->rx[nic->rx_head].len == lens[got & 3]) && (nic->rx[nic->rx_head].data[6] == (uint8_t) got));
        got++;
        pp_out(PP_RXCFG, RXCFG_SKIP_1 | RXE_OK);
        CHECK(in(PORT_ISQ) == 0);
        if (failures)
            break;
    }
    CHECK(!nic->rx_miss);
    stop();

    /* Those for other stations do not stop the ones behind them. */
    start(0x0d00, RXE_OK);
    CHECK(frame(100, 1));
    for (int i = 0; i < 5; i++)
        CHECK(frame_to(other, 100));
    CHECK(frame(100, 2) && frame_to(other, 100) && (nic->wire_count == 7));
    run(200);
    CHECK((nic->rx_count == 2) && nic->rx[(nic->rx_head + 1) % RX_QUEUE].complete && !nic->wire_count);
    CHECK(nic->rx[(nic->rx_head + 1) % RX_QUEUE].data[6] == 2);
    CHECK(!timer_is_enabled(&nic->rx_timer));
    stop();

    /* The guest is too slow: the rest is counted, each after its time. */
    start(0x0d00, 0);
    for (int i = 0; i < 8; i++)
        CHECK(frame(1500, (uint8_t) i));
    run((1524 * 4 * 8 / 10) + 20);
    CHECK((nic->rx_count == 2) && (nic->rx_miss == 3) && (nic->wire_count == 3));
    run(1524 * 4 * 8 / 10);
    CHECK((nic->rx_count == 2) && (nic->rx_miss == 6) && !nic->wire_count);
    stop();

    /* What waits goes by when the receiver, the cable or the port is not there
       any more, or the chip is reset. */
    for (int how = 0; how < 5; how++) {
        start(0x0d00, 0);
        for (int i = 0; i < 6; i++)
            CHECK(frame(100, (uint8_t) i));
        run(20);
        if (how == 0)
            pp_out(PP_LINECTL, LINECTL_TXON);
        else if (how == 1)
            cs8900_set_link_state(nic, NET_LINK_DOWN);
        else if (how == 2)
            pp_out(PP_LINECTL, LINECTL_RXON | LINECTL_TXON | LINECTL_AUIONLY);
        else if (how == 3)
            pp_out(PP_TESTCTL, TESTCTL_FDX | TESTCTL_ENDECLOOP);
        else
            pp_out(PP_SELFCTL, SELFCTL_RESET);
        CHECK(nic->wire_count == ((how == 4) ? 0 : 5));
        run(200);
        CHECK(!nic->wire_count && (nic->rx_count == ((how == 4) ? 0 : 1)) && !nic->rx_miss);
        stop();
    }

    /* So does a short one, which is filled up, and none is let in after that. */
    start(0x0d00, 0);
    CHECK(frame(100, 1) && frame(30, 2) && (nic->wire_count == 1));
    cs8900_set_link_state(nic, NET_LINK_DOWN);
    CHECK(frame(100, 3) && (nic->wire_count == 1));
    pp_out(PP_LINECTL, LINECTL_TXON);
    cs8900_set_link_state(nic, 0);
    CHECK(frame(100, 4) && (nic->wire_count == 1));
    cs8900_set_link_state(nic, NET_LINK_DOWN);
    pp_out(PP_LINECTL, LINECTL_RXON);
    run(400);
    CHECK((nic->rx_count == 1) && !nic->wire_count);
    stop();

    /* The longest frame leaves the one behind it alone. */
    start(0x4d00, 0);
    CHECK(frame(60, 1) && frame(RX_MAX, 2) && frame(200, 3));
    run(1600);
    CHECK((nic->rx_count == 3) && (nic->rx[(nic->rx_head + 2) % RX_QUEUE].len == 200));
    stop();

    /* ResetRxDMA between two frames does not cut the gap short. */
    start(0x0d00, 0);
    CHECK(frame(100, 1) && frame(100, 2));
    run(92); /* 112 bytes are 89.6 us */
    CHECK((nic->rx_count == 1) && !nic->rx_active && (nic->wire_count == 1));
    pp_out(PP_BUSCTL, BUSCTL_ENABLEIRQ | BUSCTL_RESETRXDMA);
    CHECK(!nic->rx_count && !nic->rx_active && (nic->wire_count == 1));
    run(10);
    CHECK((nic->rx_count == 1) && nic->rx_active && !nic->wire_count);
    stop();

    /* They are not in the way of a loopback frame either. */
    start(0x0d00 | RXCTL_PROMISC, 0);
    CHECK(frame(1500, 1) && frame(1500, 2) && frame(1500, 3));
    pp_out(PP_TESTCTL, TESTCTL_FDX | TESTCTL_ENDECLOOP);
    put(0x00c0, 60, 60);
    run(100);
    CHECK((nic->wire_count == 1) && nic->wire[nic->wire_head].looped && !nic->rx_miss);
    run(1300);
    CHECK((nic->rx_count == 2) && nic->rx[(nic->rx_head + 1) % RX_QUEUE].complete && !nic->wire_count);
    CHECK(nic->rx[(nic->rx_head + 1) % RX_QUEUE].len == 60);
    stop();
}

/* RxLength with and without the CRC, and the limits of the buffer. */
static void
test_receive_lengths(void)
{
    static const uint8_t addr[6] = { 0x00, 0x60, 0x11, 0x12, 0x34, 0x56 };

    start(RXE_STATUS | RXCTL_PROMISC, RXCFG_BUFFERCRC);
    frame_to(addr, 100);
    run(200);
    CHECK((pp_in(PP_RXFRAME) == 0x0104) && (pp_in(PP_RXFRAME + 2) == 104));
    CHECK(pp_in(PP_RXFRAME + 4 + 98) == (uint16_t) ((uint8_t) (98 * 7) | ((uint8_t) (99 * 7) << 8)));
    CHECK((pp_in(PP_RXFRAME + 4 + 100) == (0x7a561aa7 & 0xffff)) && (pp_in(PP_RXFRAME + 4 + 102) == (0x7a561aa7 >> 16)));
    pp_out(PP_RXCFG, RXCFG_BUFFERCRC | RXCFG_SKIP_1);
    /* A frame of 1518 bytes with its CRC is legal, and nothing holds more. */
    for (int len = 1514; len <= 1520; len++) {
        frame_to(addr, len);
        run(1300);
        CHECK((pp_in(PP_RXFRAME) == ((len == 1514) ? 0x0104 : 0x4004)) && (pp_in(PP_RXFRAME + 2) == 1518));
        pp_out(PP_RXCFG, RXCFG_BUFFERCRC | RXCFG_SKIP_1);
        CHECK(!nic->ram_used);
    }

    /* Two transmit frames leave 1068 bytes, which this fills to the last. */
    for (int len = 1063; len <= 1065; len++) {
        pp_out(PP_RXCFG, 0);
        pp_out(PP_LINECTL, LINECTL_RXON);
        put(0x00c0, 1514, 1514);
        put(0x00c0, 1514, 1514);
        frame_to(addr, len);
        CHECK(nic->ram_used == ((len < 1065) ? CS_RAM_SIZE : 3028));
        CHECK(nic->rx_miss == (len == 1065));
        run(1000);
        pp_out(PP_RXCFG, RXCFG_SKIP_1);
        pp_out(PP_LINECTL, LINECTL_RXON | LINECTL_TXON);
        run(3000);
        if (len < 1065) {
            CHECK((pp_in(PP_RXFRAME) == 0x0104) && (pp_in(PP_RXFRAME + 2) == len));
            pp_out(PP_RXCFG, RXCFG_SKIP_1);
        }
        CHECK(!nic->ram_used);
    }

    /* So do 64 of the shortest. */
    for (int i = 0; i < 65; i++) {
        frame_to(addr, 60);
        run(100);
        CHECK((nic->rx_count == ((i < 64) ? (i + 1) : 64)) && (nic->rx_miss == ((i < 64) ? 1 : 2)));
    }
    CHECK(nic->ram_used == CS_RAM_SIZE);
    for (int i = 0; i < 64; i++) {
        CHECK(pp_in(PP_RXEVENT) == 0x0104);
        drain(0);
    }
    CHECK(!nic->rx_count && !nic->ram_used);

    /* Runts are smaller, so the reports of them run out first. */
    pp_out(PP_TESTCTL, TESTCTL_FDX | TESTCTL_ENDECLOOP);
    pp_in(PP_RXMISS);
    for (int i = 0; i < 65; i++) {
        put(0x00c0 | TXCMD_PADDIS, 20, 20);
        run(100);
    }
    CHECK((nic->rx_count == 64) && (nic->rx_miss == 1));
    pp_out(PP_BUSCTL, BUSCTL_RESETRXDMA);
    /* The CRC is counted in the 8 bytes a frame has to have. */
    for (int len = 3; len < 6; len++) {
        put(0x00c0 | TXCMD_PADDIS, len, len);
        run(100);
        CHECK(pp_in(PP_RXEVENT) == ((len == 3) ? REG_RXEVENT : (RXE_RUNT | REG_RXEVENT)));
        if (len > 3) {
            CHECK(pp_in(PP_RXFRAME + 2) == len);
            pp_out(PP_RXCFG, RXCFG_SKIP_1);
        }
    }
    stop();
}

/* The early receive events (5.2.3.2). */
static void
test_early_events(void)
{
    static const uint8_t addr[6] = { 0x00, 0x60, 0x11, 0x12, 0x34, 0x56 };

    start(0x0d00, 0);
    pp_out(PP_BUFCFG, BUF_RXDEST | BUF_RX128);
    frame_to(addr, 1000);
    run(11); /* The address is in after 14 byte times, */
    CHECK(!irqs);
    run(1);
    CHECK(irqs && (nic->buf_event == BUF_RXDEST));
    run(96); /* and 128 bytes after 136, which is news in place of the address. */
    CHECK(nic->buf_event == BUF_RXDEST);
    run(1);
    CHECK(irqs && (nic->buf_event == BUF_RX128));
    CHECK(in(PORT_ISQ) == (BUF_RX128 | REG_BUFEVENT));
    CHECK(in(PORT_ISQ) == 0);
    CHECK(pp_in(PP_LINEST) == 0x5294);
    CHECK(pp_in(PP_RXCOUNT) == 128);
    run(1000);
    CHECK(pp_in(PP_LINEST) == 0x1294);
    /* It is committed until it is read, so that the next has no such events. */
    frame_to(addr, 1000);
    run(200);
    CHECK(!nic->buf_event);
    run(1000);
    pp_in(PP_RXEVENT);
    pp_in(PP_RXEVENT);
    pp_out(PP_RXCFG, RXCFG_SKIP_1);

    /* A frame the host has learned of from its address goes on to 128. */
    frame_to(addr, 1000);
    run(20);
    CHECK(pp_in(PP_BUFEVENT) == (BUF_RXDEST | REG_BUFEVENT));
    run(100);
    CHECK(pp_in(PP_BUFEVENT) == (BUF_RX128 | REG_BUFEVENT));
    run(1000);
    pp_in(PP_RXEVENT);
    pp_out(PP_RXCFG, RXCFG_SKIP_1);
    CHECK(!nic->ram_used);

    /* The event is only for frames that are longer, with their CRC. An event
       that was not read goes away as the frame ends. */
    for (int len = 123; len < 126; len++) {
        frame_to(addr, len);
        for (int i = 0; i < 150; i++) {
            run(1);
            if (nic->buf_event == BUF_RX128)
                break;
        }
        CHECK(nic->buf_event == ((len == 125) ? BUF_RX128 : 0));
        run(200);
        CHECK(!nic->buf_event && (pp_in(PP_RXEVENT) == 0x0504));
        pp_out(PP_RXCFG, RXCFG_SKIP_1);
    }

    /* A software interrupt does not make the host know of a frame. */
    frame_to(addr, 1000);
    run(5);
    pp_out(PP_BUFCFG, BUF_SWINT);
    CHECK((pp_in(PP_BUFEVENT) == (BUF_SWINT | REG_BUFEVENT)) && (cs8900_rx_visible(nic) == NULL));
    run(20);
    /* The frame that is dropped as it arrives takes its events with it. */
    CHECK(nic->buf_event == BUF_RXDEST);
    frame_to(addr, 200);
    pp_out(PP_BUSCTL, BUSCTL_ENABLEIRQ | BUSCTL_RESETRXDMA);
    CHECK(!nic->buf_event && (nic->rx_count == 1) && nic->rx_active);
    run(300);
    CHECK((pp_in(PP_RXEVENT) == 0x0504) && (pp_in(PP_RXFRAME + 2) == 200));
    pp_out(PP_RXCFG, RXCFG_SKIP_1);
    frame_to(addr, 200);
    run(300);
    CHECK(nic->rx_final == 200);
    pp_out(PP_BUSCTL, BUSCTL_ENABLEIRQ | BUSCTL_RESETRXDMA);
    CHECK(pp_in(PP_RXCOUNT) == 0);

    /* A host that reads faster than the frame arrives, by either way. */
    for (int window = 0; window < 2; window++) {
        frame_to(addr, 200);
        run(120);
        CHECK(pp_in(PP_BUFEVENT) & BUF_RX128);
        for (int i = 0; i < 204; i += 2)
            window ? cs8900_mem_readw(PP_RXFRAME + i, nic) : in(PORT_DATA0);
        CHECK(nic->ram_used);
        run(200);
        CHECK(!nic->ram_used && (pp_in(PP_RXEVENT) == 0x0504) && !nic->rx_count);
    }

    /* Rejected at its end, it gives its space back to a bid. */
    pp_out(PP_LINECTL, LINECTL_RXON);
    put(0x00c0, 1514, 1514);
    pp_out(PP_BUFCFG, BUF_RDY4TX);
    frame_to(addr, 1518);
    put(0x00c0, 1514, 0);
    CHECK(!nic->tx_ready);
    run(1300);
    CHECK(nic->tx_ready && (nic->rx_final == 0) && irqs);
    CHECK(in(PORT_ISQ) == (BUF_RDY4TX | REG_BUFEVENT));
    stop();
}

/* The memory window follows the frame if it is read in sequence. */
static void
test_window_order(void)
{
    static const uint8_t addr[6] = { 0x00, 0x60, 0x11, 0x12, 0x34, 0x56 };

    start(0x0d00, 0);
    for (int i = 0; i < 2; i++) {
        frame_to(addr, 100);
        run(200);
        CHECK(pp_in(PP_RXEVENT) == 0x0504);
        /* Some words from the middle first, */
        CHECK(cs8900_mem_readw(PP_RXFRAME + 4 + 98, nic) == (uint16_t) ((uint8_t) (98 * 7) | ((uint8_t) (99 * 7) << 8)));
        CHECK(cs8900_mem_readw(PP_RXFRAME + 4 + 20, nic) == (uint16_t) ((uint8_t) (20 * 7) | ((uint8_t) (21 * 7) << 8)));
        /* and its start again on the way. */
        for (int off = 4; off < 104; off += 2) {
            CHECK(nic->ram_used);
            cs8900_mem_readw(PP_RXFRAME + off, nic);
            if (off == 50)
                cs8900_mem_readw(PP_RXFRAME + 4, nic);
        }
        CHECK(!nic->ram_used && !nic->rx_count);
    }
    stop();
}

/* Which lengths are taken, and what is put on the wire for them. */
static void
test_transmit_lengths(void)
{
    static const struct {
        uint16_t cmd;
        int      len;
        uint16_t busst;
    } bids[] = {
        { 0x00c0,                    0,    0 },
        { 0x00c0,                    2,    0 },
        { 0x00c0,                    3,    BUSST_RDY4TX },
        { 0x00c0,                    1514, BUSST_RDY4TX },
        { 0x00c0,                    1515, BUSST_TXBIDERR },
        { 0x00c0,                    1518, BUSST_TXBIDERR },
        { 0x00c0 | TXCMD_INHIBITCRC, 1518, BUSST_RDY4TX },
        { 0x00c0 | TXCMD_INHIBITCRC, 1519, BUSST_TXBIDERR },
        { 0x00c0,                    1519, BUSST_TXBIDERR },
        { 0x00c0,                    101,  BUSST_RDY4TX }
    };
    static const struct {
        uint16_t cmd;
        int      len;
        int      time; /* bytes on the wire, with the preamble and the gap */
        int      sent; /* bytes the network gets */
    } frames[] = {
        { 0x00c0,                                   41,  84,  60 },
        { 0x00c0,                                   59,  84,  60 },
        { 0x00c0,                                   60,  84,  60 },
        { 0x00c0,                                   61,  85,  61 },
        { 0x00c0 | TXCMD_PADDIS,                    41,  65,  0 },
        { 0x00c0 | TXCMD_PADDIS,                    60,  84,  60 },
        { 0x00c0 | TXCMD_INHIBITCRC,                100, 120, 0 }, /* a CRC that is wrong */
        { 0x00c0 | TXCMD_INHIBITCRC | TXCMD_PADDIS, 3,   23,  0 }
    };
    uint32_t crc;

    start(0x0d00, 0);
    pp_out(PP_BUFCFG, BUF_RDY4TX);
    for (size_t i = 0; i < (sizeof(bids) / sizeof(bids[0])); i++) {
        put(bids[i].cmd, bids[i].len, 0);
        CHECK(pp_in(PP_BUSST) == (bids[i].busst | 0x18));
        CHECK(nic->ram_used == ((bids[i].busst == BUSST_RDY4TX) ? ((bids[i].len + 1) & ~1) : 0));
        CHECK(!nic->buf_event); /* Rdy4Tx is for those that waited. */
        CHECK(pp_in(PP_TXCMD_RO) == (bids[i].cmd | 0x09));
    }

    for (size_t i = 0; i < (sizeof(frames) / sizeof(frames[0])); i++) {
        for (int j = 0; j < TX_QUEUE; j++)
            memset(nic->tx[j].data, 0xee, sizeof(nic->tx[j].data));
        sent = 0;
        put(frames[i].cmd, frames[i].len, frames[i].len);
        CHECK(nic->tx_active && !nic->tx_loading);
        CHECK(due_in(&nic->tx_timer, (frames[i].time * BYTE_USEC)));
        run(1000);
        CHECK(pp_in(PP_TXEVENT) == (TXE_OK | REG_TXEVENT));
        CHECK(pp_in(PP_TXEVENT) == REG_TXEVENT);
        CHECK(frames[i].sent ? sent_is(1, frames[i].sent, frames[i].len) : !sent);
        CHECK(!nic->ram_used && !nic->tx_count);
    }

    /* The host's own CRC, whole and with one byte of it off. */
    for (int bad = -1; bad < 4; bad++) {
        sent = 0;
        crc  = 0x0442018cu ^ ((bad < 0) ? 0 : (1u << (bad * 8)));
        put(0x00c0 | TXCMD_INHIBITCRC, 64, 60);
        out(PORT_DATA0, (uint16_t) crc);
        out(PORT_DATA0, (uint16_t) (crc >> 16));
        run(200);
        CHECK((bad < 0) ? sent_is(1, 60, 60) : !sent);
    }
    stop();
}

/* The levels at which a frame is started (table 34), and a host that keeps up
   with it or doesn't. */
static void
test_early_transmit(void)
{
    static const int level[4] = { 5, 381, 1021, 1500 };
    int              loaded;

    for (int i = 0; i < 4; i++) {
        start(0x0d00, 0);
        put((uint16_t) (i << 6), 1500, 0);
        for (loaded = 0; !nic->tx_active; loaded++)
            cs8900_writeb(PORT_DATA0 + (loaded & 1), (uint8_t) (loaded * 3), nic);
        CHECK(loaded == level[i]);
        for (; loaded < 1500; loaded++) {
            if (!(loaded % 100))
                run(70);
            cs8900_writeb(PORT_DATA0 + (loaded & 1), (uint8_t) (loaded * 3), nic);
        }
        run(1300);
        CHECK(sent_is(1, 1500, 1500));
        stop();
    }

    /* It is on the wire no longer for the pauses: 224 bytes, 179.2 us. */
    start(0x0d00, 0);
    put(0, 200, 0);
    for (int i = 0; i < 200; i++) {
        cs8900_writeb(PORT_DATA0, (uint8_t) (i * 3), nic);
        if (i == 4)
            CHECK(due_in(&nic->tx_timer, (13 * BYTE_USEC)));
        if ((i == 60) || (i == 120))
            run(40);
    }
    run(98);
    CHECK(!sent);
    run(2);
    CHECK(sent_is(1, 200, 200));

    /* 100 bytes are sent after 86.4 us, and then there are no more. */
    pp_out(PP_BUFCFG, BUF_TXUNDERRUN | BUF_RDY4TX);
    pp_in(PP_TXEVENT);
    sent = 0;
    put(0, 1514, 100);
    CHECK(nic->tx_active);
    run(86);
    CHECK(!irqs && nic->tx_active);
    run(1);
    CHECK(irqs && !nic->tx_active && !nic->tx_count && !nic->ram_used && !nic->tx_loading);
    CHECK(in(PORT_ISQ) == (BUF_TXUNDERRUN | REG_BUFEVENT));
    CHECK(in(PORT_ISQ) == 0);
    out(PORT_DATA0, 0x5555);
    run(1500);
    CHECK(!sent && !nic->tx_count && (pp_in(PP_TXEVENT) == REG_TXEVENT));

    /* A new command leaves the frame on the wire without data. What waited
       for its space gets it, and is sent. */
    frame(1514, 0xa1);
    run(1300);
    put(0, 1514, 100);
    put(0x00c0, 1514, 0);
    CHECK(nic->tx_active && !nic->tx_loading && !nic->tx_ready && nic->tx_bid);
    run(90);
    CHECK(in(PORT_ISQ) == (BUF_TXUNDERRUN | BUF_RDY4TX | REG_BUFEVENT));
    CHECK(pp_in(PP_BUSST) & BUSST_RDY4TX);
    pp_out(PP_LINECTL, LINECTL_RXON);
    for (int i = 0; i < 1514; i += 2)
        out(PORT_DATA0, (uint16_t) ((uint8_t) (i * 3) | ((uint8_t) ((i + 1) * 3) << 8)));
    run(1300);
    CHECK(!sent && !nic->tx_active);
    pp_out(PP_LINECTL, LINECTL_RXON | LINECTL_TXON);
    run(1300);
    CHECK(sent_is(1, 1514, 1514));
    stop();

    /* The same with room for the second, which follows at once. */
    start(0x0d00, 0);
    put(0, 200, 100);
    put(0x00c0, 200, 200);
    CHECK((nic->tx_count == 2) && nic->tx_active);
    run(90);
    CHECK((nic->tx_count == 1) && nic->tx_active);
    run(200);
    CHECK(sent_is(1, 200, 200) && !nic->ram_used);
    stop();
}

/* Bids that wait, are given up, or force their way. */
static void
test_transmit_bids(void)
{
    /* What makes room for a bid, and so an interrupt. */
    for (int how = 0; how < 6; how++) {
        start(0x0d00, 0);
        pp_out(PP_BUFCFG, (how == 5) ? BUF_RXMISS : BUF_RDY4TX);
        for (int i = 0; i < 2; i++) {
            frame(1514, 0xa1);
            run(1300);
        }
        put(0x00c0, 1060, 0); /* It takes the last byte, */
        CHECK((pp_in(PP_BUSST) == (BUSST_RDY4TX | 0x18)) && (nic->ram_used == CS_RAM_SIZE));
        put(0x00c0, 1061, 0); /* and this is two too many. */
        CHECK((pp_in(PP_BUSST) == 0x18) && nic->tx_bid && (nic->ram_used == 3036));
        out(PORT_DATA0, 0x5555);
        run(100);
        CHECK(!nic->tx_count && !irqs);
        switch (how) {
            case 0: /* the frame is read to its end */
                pp_in(PP_RXEVENT);
                drain(0);
                break;
            case 1: /* skipped */
                pp_in(PP_RXEVENT);
                pp_out(PP_RXCFG, RXCFG_SKIP_1);
                break;
            case 2: /* passed over for the next */
                pp_in(PP_RXEVENT);
                CHECK(!nic->tx_ready);
                pp_in(PP_RXEVENT);
                break;
            case 3: /* the buffer is emptied */
                pp_out(PP_BUSCTL, BUSCTL_ENABLEIRQ | BUSCTL_RESETRXDMA);
                break;
            default: /* read by RxStatus, and in the last case with the interrupt off */
                pp_in(PP_RXFRAME);
                drain(0);
                break;
        }
        CHECK((pp_in(PP_BUSST) == (BUSST_RDY4TX | 0x18)) && !nic->tx_bid);
        CHECK(!irqs == (how == 5));
        CHECK(in(PORT_ISQ) == ((how == 5) ? 0 : (BUF_RDY4TX | REG_BUFEVENT)));
        stop();
    }

    /* A transmit that ends makes room as well, and starts the next. */
    start(0x0d00, 0);
    pp_out(PP_BUFCFG, BUF_RDY4TX);
    for (int i = 0; i < 2; i++)
        put(0x00c0, 1514, 1514);
    put(0x00c0, 1071, 0);
    CHECK(nic->tx_bid && (nic->tx_count == 2));
    run(1200);
    CHECK(nic->tx_bid && !sent);
    run(40);
    CHECK(sent_is(1, 1514, 1514) && nic->tx_ready && nic->tx_active && irqs);
    /* A bid that is given up, granted or not, leaves nothing. */
    put(0x00c0, 2, 0);
    CHECK((nic->ram_used == 1514) && !nic->tx_ready && !nic->tx_bid);
    put(0x00c0, 1515, 0);
    CHECK(pp_in(PP_BUSST) == (BUSST_TXBIDERR | 0x18));
    put(0x00c0, 2, 0);
    CHECK(pp_in(PP_BUSST) == 0x18);
    run(1300);
    CHECK((sent == 2) && !nic->ram_used);

    /* A frame half written is lost to the next command, and not the one that
       is on the wire. */
    put(0x00c0, 301, 100);
    CHECK((nic->tx_count == 1) && nic->tx_loading && !nic->tx_active);
    put(0x00c0, 200, 200);
    CHECK((nic->tx_count == 1) && nic->tx_active && !nic->tx_loading && (nic->ram_used == 200));
    put(0x00c0, 301, 100);
    CHECK((nic->tx_count == 2) && (nic->ram_used == 502));
    put(0x00c0, 2, 0);
    CHECK((nic->tx_count == 1) && (nic->ram_used == 200) && !nic->tx_loading);
    out(PORT_DATA0, 0x5555);
    run(300);
    CHECK(sent_is(3, 200, 200) && !nic->ram_used);

    /* Force clears them all, on the wire or not. */
    put(0x00c0, 301, 301);
    put(0x00c0, 200, 200);
    put(0x00c0, 200, 100);
    CHECK((nic->tx_count == 3) && nic->tx_active);
    put(0x00c0 | TXCMD_FORCE, 101, 0);
    CHECK(!nic->tx_count && !nic->tx_active && !timer_is_enabled(&nic->tx_timer) && nic->tx_ready);
    CHECK((nic->ram_used == 102) && !nic->tx_loading);
    run(1000);
    CHECK(sent == 3);
    put(0x00c0, 300, 300);
    run(1000);
    CHECK(sent_is(4, 300, 300) && !nic->ram_used);

    /* The transmitter holds 32 frames here, and they leave in order. */
    pp_out(PP_LINECTL, LINECTL_RXON);
    pp_in(PP_BUFEVENT);
    for (int i = 0; i < TX_QUEUE; i++) {
        out(PORT_TXCMD, 0x00c0);
        out(PORT_TXLEN, 3);
        out(PORT_DATA0, (uint16_t) (i | 0x4400));
        out(PORT_DATA0, 0x0055);
    }
    put(0x00c0, 3, 0);
    CHECK((nic->tx_count == TX_QUEUE) && nic->tx_bid && !nic->tx_ready);
    sent = 0;
    pp_out(PP_LINECTL, LINECTL_RXON | LINECTL_TXON);
    for (int i = 0; i < TX_QUEUE; i++) {
        run(68);
        CHECK((sent == (i + 1)) && (sent_data[0] == i) && (sent_data[1] == 0x44) && (sent_data[2] == 0x55));
        CHECK(!sent_data[3] && nic->tx_ready);
    }
    stop();
}

/* Transmits that the wire has something to say about, and their reports. */
static void
test_transmit_events(void)
{
    /* Nothing is on the AUI, */
    start(0x0d00, 0);
    pp_out(PP_TXCFG, TXE_LOSSOFCRS);
    pp_out(PP_LINECTL, LINECTL_RXON | LINECTL_TXON | LINECTL_AUIONLY);
    CHECK(pp_in(PP_LINEST) == 0x1194);
    put(0x00c0, 60, 60);
    run(100);
    CHECK(irqs && !sent);
    CHECK(in(PORT_ISQ) == (TXE_OK | TXE_LOSSOFCRS | TXE_SQEERROR | REG_TXEVENT));
    CHECK((in(PORT_ISQ) == 0) && !irqs);
    /* which automatic selection goes to without a link. */
    pp_out(PP_LINECTL, LINECTL_RXON | LINECTL_TXON | LINECTL_AUTO);
    CHECK(pp_in(PP_LINEST) == 0x1294);
    cs8900_set_link_state(nic, NET_LINK_DOWN);
    CHECK(pp_in(PP_LINEST) == 0x1114);
    put(0x00c0, 60, 60);
    run(100);
    CHECK(pp_in(PP_TXEVENT) == (TXE_OK | TXE_LOSSOFCRS | TXE_SQEERROR | REG_TXEVENT));
    CHECK(!irqs);

    /* 10BASE-T waits for one, */
    pp_out(PP_LINECTL, LINECTL_RXON | LINECTL_TXON);
    CHECK(pp_in(PP_LINEST) == 0x1214);
    put(0x00c0, 60, 60);
    run(100);
    CHECK(!nic->tx_active && (nic->tx_count == 1));
    cs8900_set_link_state(nic, 0);
    CHECK(nic->tx_active);
    run(100);
    CHECK(sent_is(1, 60, 60));
    CHECK(pp_in(PP_TXEVENT) == (TXE_OK | REG_TXEVENT));
    /* or not, if it is told so. */
    cs8900_set_link_state(nic, NET_LINK_DOWN);
    put(0x00c0, 60, 60);
    CHECK(!nic->tx_active);
    pp_out(PP_TESTCTL, TESTCTL_DISABLELT);
    CHECK(nic->tx_active);
    run(100);
    CHECK((sent == 1) && (pp_in(PP_TXEVENT) == (TXE_OK | REG_TXEVENT)));
    stop();

    /* The collision test: 16 of them, or one. */
    start(0x0d00, 0);
    pp_out(PP_TESTCTL, TESTCTL_ENDECLOOP);
    pp_out(PP_TXCFG, TXE_OK);
    put(0x00c0 | TXCMD_ONECOLL, 60, 60);
    run(100);
    CHECK(!irqs && !sent);
    pp_out(PP_TXCFG, TXCFG_ANYCOLL);
    CHECK(irqs && (in(PORT_ISQ) == ((1 << 11) | REG_TXEVENT)));
    CHECK(in(PORT_ISQ) == 0);
    pp_out(PP_TXCFG, TXE_16COLL);
    put(0x00c0, 60, 60);
    run(100);
    CHECK(irqs && (in(PORT_ISQ) == (0xf800 | REG_TXEVENT)));
    CHECK(in(PORT_ISQ) == 0);
    CHECK(pp_in(PP_TXCOL) == ((17 << 6) | REG_TXCOL));
    CHECK(pp_in(PP_TXCOL) == REG_TXCOL);
    /* The count is reported as it gets to 200h. */
    pp_out(PP_TXCFG, 0);
    pp_out(PP_BUFCFG, BUF_TXCOLOVF);
    nic->tx_col = 0x1fe;
    put(0x00c0 | TXCMD_ONECOLL, 60, 60);
    run(100);
    CHECK(!irqs && (nic->tx_col == 0x1ff));
    put(0x00c0, 60, 60);
    run(100);
    CHECK(irqs && nic->tx_col_ovf);
    pp_out(PP_BUFCFG, 0);
    CHECK(!irqs);
    pp_out(PP_BUFCFG, BUF_TXCOLOVF);
    CHECK(in(PORT_ISQ) == ((0x20f << 6) | REG_TXCOL));
    CHECK((in(PORT_ISQ) == 0) && !irqs && !nic->tx_col_ovf);
    /* No collision is not any. */
    pp_in(PP_TXEVENT);
    pp_out(PP_TESTCTL, 0);
    pp_out(PP_TXCFG, TXCFG_ANYCOLL);
    put(0x00c0, 60, 60);
    run(100);
    CHECK(!irqs && (sent == 1));

    /* Of reports without an interrupt, there is only the last, */
    pp_out(PP_TXCFG, 0);
    for (int i = 0; i < 3; i++) {
        put(0x00c0, 60, 60);
        run(100);
        CHECK(nic->tx_report_count == 1);
    }
    pp_in(PP_TXEVENT);
    /* and of the others there are 32 and the last. */
    pp_out(PP_TXCFG, TXE_OK);
    for (int i = 0; i < (TX_REPORTS + 1); i++) {
        put(0x00c0, 60, 60);
        run(100);
    }
    pp_out(PP_LINECTL, LINECTL_TXON | LINECTL_AUIONLY);
    put(0x00c0, 60, 60);
    run(100);
    for (int i = 0; i < TX_REPORTS; i++)
        CHECK(in(PORT_ISQ) == (((i < (TX_REPORTS - 1)) ? TXE_OK : (TXE_OK | TXE_LOSSOFCRS | TXE_SQEERROR)) | REG_TXEVENT));
    CHECK(in(PORT_ISQ) == 0);

    /* A loopback frame that finds one on the wire is lost. */
    pp_out(PP_LINECTL, LINECTL_RXON | LINECTL_TXON);
    pp_out(PP_TESTCTL, TESTCTL_FDX | TESTCTL_ENDECLOOP);
    put(0x00c0, 60, 60);
    timer_on_auto(&nic->rx_timer, 1000.0);
    cs8900_rx_wire(nic, sent_data, 60, 0, 1);
    run(100);
    CHECK(nic->rx_miss == 1);
    nic->wire_count = 0;
    /* The AUI has a bit of its own for it. */
    pp_out(PP_LINECTL, LINECTL_RXON | LINECTL_TXON | LINECTL_AUIONLY);
    put(0x00c0, 60, 60);
    run(100);
    CHECK((nic->rx_miss == 1) && !nic->wire_count);
    pp_out(PP_TESTCTL, TESTCTL_AUILOOP | TESTCTL_ENDECLOOP);
    put(0x00c0, 60, 60);
    run(80);
    CHECK((nic->wire_count == 1) && (nic->wire[nic->wire_head].len == 60));
    stop();
}

/* A read of an event register takes back its interrupt. */
static void
test_direct_reads(void)
{
    static const struct {
        uint16_t addr;
        uint16_t val;
    } events[] = {
        { PP_RXEVENT,  0x0504 },
        { PP_TXEVENT,  TXE_OK | REG_TXEVENT },
        { PP_BUFEVENT, BUF_RXMISS | REG_BUFEVENT },
        { PP_RXMISS,   (0x200 << 6) | REG_RXMISS },
        { PP_TXCOL,    (0x200 << 6) | REG_TXCOL }
    };

    for (int i = 0; i < 5; i++) {
        start(0x0d00, 0x0100);
        pp_out(PP_TXCFG, TXE_OK);
        if (i == 0)
            frame(60, 0xa1);
        else if (i == 1)
            put(0x00c0, 60, 60);
        else {
            nic->buf_event   = (i == 2) ? BUF_RXMISS : 0;
            nic->rx_miss     = (i == 3) ? 0x200 : 0;
            nic->rx_miss_ovf = (i == 3);
            nic->tx_col      = (i == 4) ? 0x200 : 0;
            nic->tx_col_ovf  = (i == 4);
            pp_out(PP_BUFCFG, BUF_RXMISS | BUF_MISSOVF | BUF_TXCOLOVF);
        }
        run(100);
        CHECK(irqs);
        CHECK(pp_in(events[i].addr) == events[i].val);
        CHECK(!irqs && !cs8900_isq_front(nic));
        stop();
    }
}

/* An EEPROM with these words in its Reset Configuration Block. */
static void
load_eeprom(const uint16_t *words, int count)
{
    uint8_t sum;

    nic->eeprom[0] = (uint16_t) (0xa100 | ((count + 1) * 2));
    sum            = (uint8_t) (0xa1 + ((count + 1) * 2));
    for (int i = 0; i < count; i++) {
        nic->eeprom[i + 1] = words[i];
        sum += (uint8_t) words[i] + (uint8_t) (words[i] >> 8);
    }
    nic->eeprom[count + 1] = (uint16_t) ((uint8_t) -sum << 8);
}

/* What the chip takes from its EEPROM, and doesn't. */
static void
test_eeprom_load(void)
{
    static const uint16_t block[] = {
        0x0000 | PP_IOBASE,  0x0340,
        0x0000 | PP_RXCFG,   0xffff,
        0x0000 | PP_TESTCTL, 0x4080,
        0x0000 | PP_SELFCTL, 0xffff,
        0x1000 | PP_IA,      0x2211, 0x4433,
        0x1000 | 0x015e,     0x5555, 0x6666, /* The second is past the registers. */
        0x0000 | PP_INTNUM,  0x0001
    };
    uint16_t sum = 0;

    /* What the settings make of it (AN83). */
    start(0x0d00, 0);
    for (int i = 0x1c; i < 0x30; i++)
        sum += nic->eeprom[i];
    CHECK(!sum && (nic->eeprom[0x1c] == 0x6000) && (nic->eeprom[0x1f] == 0x11b0) && (nic->eeprom[0x24] == 0x0821));
    CHECK((nic->eeprom[0x1d] == 0x1211) && (nic->eeprom[0x1e] == 0x5634) && !nic->eeprom[0x20] && !nic->eeprom[0x30]);
    CHECK(!memcmp(&nic->eeprom[0x28], &nic->eeprom[0x1c], 6) && !memcmp(&nic->eeprom[0x05], &nic->eeprom[0x1c], 6));

    load_eeprom(block, sizeof(block) / sizeof(block[0]));
    cs8900_reset(nic);
    CHECK((nic->io_base == 0x340) && (pp_in(PP_SELFST) & SELFST_EEPROMOK));
    CHECK((pp_in(PP_RXCFG) == 0xffc3) && (pp_in(PP_TESTCTL) == 0x4099) && (pp_in(PP_SELFCTL) == 0xfe95));
    CHECK((pp_in(PP_IA) == 0x2211) && (pp_in(PP_IA + 2) == 0x4433) && (pp_in(PP_IA + 4) == 0));
    CHECK((pp_in(0x15e) == 0x5555) && (pp_in(PP_INTNUM) == 1) && (pp_in(PP_RXCTL) == 0x0005));

    /* A wrong sum, a wrong header with the right sum, and lengths of none and
       too many. */
    for (int i = 0; i < 4; i++) {
        const uint8_t words = (nic->eeprom[0] & 0xff) / 2;

        if (i == 0)
            nic->eeprom[4] ^= 0x0100;
        else if (i == 1) {
            nic->eeprom[0] ^= 0x2000;
            nic->eeprom[words] += (nic->eeprom[0] & 0x2000) ? 0xe000 : 0x2000;
        } else
            nic->eeprom[0] = (i == 2) ? 0xa100 : 0xa180;
        cs8900_reset(nic);
        CHECK(!nic->eeprom_ok && (nic->io_base == 0x300) && (pp_in(PP_INTNUM) == 4));
        CHECK(pp_in(PP_SELFST) == 0x1316);
        load_eeprom(block, sizeof(block) / sizeof(block[0]));
        cs8900_reset(nic);
        CHECK(nic->eeprom_ok && (nic->io_base == 0x340));
    }
    stop();
}

/* The commands that clear or fill it. */
static void
test_eeprom_commands(void)
{
    remove(NVR_FILE);
    start(0x0d00, 0);
    /* Without a write enable, they do nothing. */
    eeprom(0x0305, 0);
    eeprom(0x0020, 0);
    eeprom(0x0010, 0x1234);
    CHECK((nic->eeprom[0] == 0xa110) && (nic->eeprom[5] == 0x6000));
    eeprom(0x0030, 0);
    pp_out(PP_EECMD, 0x0231);
    CHECK(due_in(&nic->si_timer, EE_READ_USEC));
    /* One is lost while another is busy, and so is one for decode logic. */
    pp_out(PP_EECMD, 0x0305);
    CHECK(nic->eeprom[5] == 0x6000);
    run(100);
    pp_out(PP_EECMD, 0x0705);
    CHECK((nic->eeprom[5] == 0x6000) && !timer_is_enabled(&nic->si_timer));
    eeprom(0x0305, 0);
    CHECK((nic->eeprom[5] == 0xffff) && (nic->eeprom[4] == (0x2000 | PP_IA)));
    eeprom(0x0205, 0);
    CHECK(pp_in(PP_EEDATA) == 0xffff);
    eeprom(0x0010, 0x1234);
    for (int i = 0; i < EEPROM_WORDS; i++)
        CHECK(nic->eeprom[i] == 0x1234);
    eeprom(0x0020, 0x1234);
    for (int i = 0; i < EEPROM_WORDS; i++)
        CHECK(nic->eeprom[i] == 0xffff);
    eeprom(0x0100, 0x5678);
    eeprom(0x013f, 0x9abc);
    pp_out(PP_EECMD, 0x0000);
    CHECK(due_in(&nic->si_timer, EE_CMD_USEC));
    run(100);
    stop();
    /* All of it is in the file. */
    start_timers();
    nic = cs8900_init(&cs8900a_device);
    CHECK((nic->eeprom[0] == 0x5678) && (nic->eeprom[1] == 0xffff) && (nic->eeprom[62] == 0xffff) && (nic->eeprom[63] == 0x9abc));
    CHECK(!nic->eeprom_ok && (nic->io_base == 0x300));
    stop();
    remove(NVR_FILE);
}

/* The ports a byte at a time, in 16-bit mode. */
static void
test_byte_ports(void)
{
    static const uint8_t addr[6] = { 0x00, 0x60, 0x11, 0x12, 0x34, 0x56 };

    start(0x0d00, 0);
    /* The low half waits for the high one. */
    out(PORT_PPPTR, 0x0fff);
    cs8900_writeb(PORT_PPPTR, (uint8_t) PP_RXCTL, nic);
    CHECK(nic->pp_ptr == 0x0fff);
    cs8900_writeb(PORT_PPPTR + 1, (uint8_t) (PP_RXCTL >> 8), nic);
    CHECK(nic->pp_ptr == PP_RXCTL);
    cs8900_writeb(PORT_PPDAT0, 0x80, nic);
    CHECK(cs8900_reg(nic, PP_RXCTL) == 0x0d05);
    cs8900_writeb(PORT_PPDAT0 + 1, 0x01, nic);
    CHECK(cs8900_reg(nic, PP_RXCTL) == 0x0185);

    cs8900_writeb(PORT_TXCMD, 0xc0, nic);
    cs8900_writeb(PORT_TXCMD + 1, 0x00, nic);
    cs8900_writeb(PORT_TXLEN, 0x2d, nic);
    cs8900_writeb(PORT_TXLEN + 1, 0x01, nic);
    CHECK((nic->tx_len == 301) && nic->tx_ready && (cs8900_reg(nic, PP_TXCMD_RO) == 0x00c9));
    for (int i = 0; i < 301; i++)
        cs8900_writeb(PORT_DATA0 + (i & 3), (uint8_t) (i * 3), nic);
    run(300);
    CHECK(sent_is(1, 301, 301));

    frame_to(addr, 101);
    run(200);
    out(PORT_PPPTR, PP_RXEVENT);
    CHECK((cs8900_readb(PORT_PPDAT0, nic) == 0x04) && (cs8900_readb(PORT_PPDAT0 + 1, nic) == 0x01));
    CHECK((cs8900_readb(PORT_DATA0, nic) == 0x04) && (cs8900_readb(PORT_DATA0 + 1, nic) == 0x01));
    CHECK((cs8900_readb(PORT_DATA0, nic) == 101) && (cs8900_readb(PORT_DATA0 + 1, nic) == 0));
    for (int i = 0; i < 101; i++)
        CHECK(cs8900_readb(PORT_DATA0 + (i & 3), nic) == ((i < 6) ? addr[i] : (uint8_t) (i * 7)));
    CHECK(!nic->ram_used);

    /* The high half is only good once, and only for its port. */
    out(PORT_PPPTR, 0x8000 | PP_IA);
    CHECK((cs8900_readb(PORT_PPDAT0, nic) == 0x00) && (nic->pp_ptr == (0x8000 | (PP_IA + 2))));
    CHECK((cs8900_readb(PORT_PPDAT0 + 1, nic) == 0x60) && (nic->pp_ptr == (0x8000 | (PP_IA + 2))));
    CHECK((cs8900_readb(PORT_PPDAT0 + 1, nic) == 0x12) && (nic->pp_ptr == (0x8000 | (PP_IA + 4))));
    CHECK((cs8900_readb(PORT_PPDAT0, nic) == 0x34) && (cs8900_readb(PORT_PPPTR + 1, nic) == 0xb1));
    /* A low half is always a new access. */
    out(PORT_PPPTR, 0x8000 | PP_IA);
    CHECK((cs8900_readb(PORT_PPDAT0, nic) == 0x00) && (cs8900_readb(PORT_PPDAT0, nic) == 0x11));
    /* A word at an odd port is the one below it. */
    out(PORT_PPPTR + 1, PP_ID);
    CHECK((in(PORT_PPDAT0 + 1) == CHIP_ID) && (in(PORT_PPPTR + 1) == 0x3000));
    /* The pointer goes around within the page. */
    out(PORT_PPPTR, 0x8ffe);
    in(PORT_PPDAT0);
    CHECK(in(PORT_PPPTR) == 0xb000);
    out(PORT_PPPTR, 0x0ffe);
    CHECK(in(PORT_PPDAT1) == CHIP_ID);
    stop();
}

/* The memory window: where it is, and writes to it. */
static void
test_window(void)
{
    start(0x0d00, 0);
    CHECK(!window_base);
    pp_out(PP_BUSCTL, BUSCTL_MEMORYE);
    CHECK(!window_base); /* It has no address yet. */
    pp_out(PP_MEMBASE, 0x8fff);
    pp_out(PP_MEMBASE + 2, 0xfffc);
    CHECK((window_base == 0xc8000) && (window_size == 0x1000));
    pp_out(PP_BUSCTL, 0);
    CHECK(!window_base);
    pp_out(PP_BUSCTL, BUSCTL_MEMORYE);
    CHECK(window_base == 0xc8000);

    cs8900_mem_writew(0xc8000 + PP_RXCTL, 0x0d80, nic);
    CHECK(cs8900_mem_readw(0xc8000 + PP_RXCTL, nic) == 0x0d85);
    cs8900_mem_writeb(0xc8000 + PP_RXCTL, 0x40, nic);
    CHECK(cs8900_reg(nic, PP_RXCTL) == 0x0d85);
    cs8900_mem_writeb(0xc8000 + PP_RXCTL + 1, 0x01, nic);
    CHECK(cs8900_reg(nic, PP_RXCTL) == 0x0145);
    /* A high byte that is read again is a new access. */
    CHECK((cs8900_mem_readb(0xc8000 + PP_RXCTL, nic) == 0x45) && (cs8900_mem_readb(0xc8000 + PP_RXCTL + 1, nic) == 0x01));
    cs8900_mem_writew(0xc8000 + PP_RXCTL, 0x0d80, nic);
    CHECK(cs8900_mem_readb(0xc8000 + PP_RXCTL + 1, nic) == 0x0d);

    /* A frame, its bytes at their addresses, whichever is first. */
    cs8900_mem_writew(0xc8000 + PP_TXCMD, 0x00c0, nic);
    cs8900_mem_writew(0xc8000 + PP_TXLEN, 101, nic);
    CHECK(cs8900_mem_readw(0xc8000 + PP_BUSST, nic) & BUSST_RDY4TX);
    for (int i = 0; i < 100; i += 2)
        cs8900_mem_writew(0xc8000 + PP_TXFRAME + i, (uint16_t) ((uint8_t) (i * 3) | ((uint8_t) ((i + 1) * 3) << 8)), nic);
    CHECK(nic->tx_loading && !nic->tx_active);
    cs8900_mem_writeb(0xc8000 + PP_TXFRAME + 101, 0x11, nic); /* past its end */
    CHECK(nic->tx_loading);
    cs8900_mem_writeb(0xc8000 + PP_TXFRAME + 100, (uint8_t) (100 * 3), nic);
    run(200);
    CHECK(sent_is(1, 101, 101));

    /* It goes with the registers. */
    pp_out(PP_SELFCTL, SELFCTL_SUSPEND);
    CHECK(!window_base && (nic->io_base == 0x300));
    stop();
}

/* A PacketPage register of a card in 8-bit mode, as AN181 reaches it. */
static uint16_t
pp_in8(uint16_t addr)
{
    uint8_t low;

    outb(base8 + 0xa, (uint8_t) addr);
    outb(base8 + 0xb, (uint8_t) (addr >> 8));
    low = inb(base8 + 0xc);
    return (uint16_t) (low | (inb(base8 + 0xd) << 8));
}

static void
pp_out8(uint16_t addr, uint16_t val)
{
    outb(base8 + 0xa, (uint8_t) addr);
    outb(base8 + 0xb, (uint8_t) (addr >> 8));
    outb(base8 + 0xc, (uint8_t) val);
    outb(base8 + 0xd, (uint8_t) (val >> 8));
}

/* An 8-bit card, set up the way a driver would do it. */
static void
start8(void)
{
    static const uint16_t mac[3] = { 0x6000, 0x1211, 0x5634 };

    start_timers();
    cfg_width = 8;
    cfg_base  = base8;
    nic       = cs8900_init(&cs8900a_device);
    cfg_width = 16;
    cfg_base  = 0x300;
    run(RESET_USEC + 1);
    for (int i = 0; i < 3; i++)
        pp_out8(PP_IA + (i * 2), mac[i]);
    pp_out8(PP_RXCTL, 0x0d00);
    pp_out8(PP_LINECTL, LINECTL_RXON | LINECTL_TXON);
}

/* RxStatus or RxLength, the high byte first. */
static uint16_t
header8(void)
{
    uint8_t high = inb(base8 + 1);

    return (uint16_t) ((high << 8) | inb(base8));
}

/* A frame from the network with different bytes in it. */
static void
frame8(int len)
{
    static const uint8_t addr[6] = { 0x00, 0x60, 0x11, 0x12, 0x34, 0x56 };
    uint8_t              buf[RX_MAX];

    for (int i = 0; i < len; i++)
        buf[i] = (i < 6) ? addr[i] : (uint8_t) (i * 7);
    CHECK(cs8900_rx(nic, buf, len));
    run(1300);
}

static void
test_8bit_registers(void)
{
    static const uint16_t wired[4] = { 0, 1, 2, 3 };
    FILE                 *fp;

    remove(NVR_FILE);
    start8();
    /* The board decodes the base, and the chip is at 300h all the same. */
    CHECK(nic->eight_bit && (nic->io_base == base8) && !mappings);
    CHECK((pp_in8(PP_IOBASE) == 0x0300) && (inb(base8 ^ 0x60) == 0xff));
    CHECK(!ports[0].inw && !ports[0].outw);
    CHECK((pp_in8(PP_ID) == CHIP_ID) && (pp_in8(PP_REV) == CHIP_REV));
    CHECK(pp_in8(PP_SELFST) == (SELFST_INITD | 0x16));
    outw(base8 + 0xa, PP_ID);
    CHECK(inw(base8 + 0xc) == CHIP_ID);
    CHECK(inw(base8 + 0xa) == 0x3000);

    /* The pointer stays where it is. */
    outw(base8 + 0xa, 0x8000 | PP_RXCFG);
    for (int i = 0; i < 3; i++) {
        CHECK((inw(base8 + 0xc) & REG_NUMBER) == 3);
        CHECK((inw(base8 + 0xe) & REG_NUMBER) == 5);
    }
    outw(base8 + 0xc, 0x0100);
    CHECK(inw(base8 + 0xa) == (0xb000 | PP_RXCFG));
    CHECK((pp_in8(PP_RXCFG) == 0x0103) && (pp_in8(PP_RXCTL) == 0x0d05));
    pp_out8(PP_RXCFG, 0);

    /* Each half of a register can be written alone. */
    outw(base8 + 0xa, PP_RXCTL);
    outb(base8 + 0xc, 0x80);
    CHECK(pp_in8(PP_RXCTL) == 0x0d85);
    outb(base8 + 0xd, 0x05);
    CHECK(pp_in8(PP_RXCTL) == 0x0585);
    /* A byte that is read again is a new access. */
    CHECK((inb(base8 + 0xc) == 0x85) && (inb(base8 + 0xd) == 0x05));
    nic->regs[PP_RXCTL + 1] = 0x07;
    CHECK(inb(base8 + 0xd) == 0x07);
    nic->regs[PP_RXCTL + 1] = 0x05;
    CHECK(inb(base8 + 0xc) == 0x85);
    /* What was read before a write is not kept over it. */
    outb(base8 + 0xc, 0x85);
    CHECK(inb(base8 + 0xc) == 0x85);
    outb(base8 + 0xd, 0x0d);
    CHECK(inb(base8 + 0xd) == 0x0d);

    /* Commands to an EEPROM that is not there, and no file for it. */
    pp_out8(PP_EECMD, 0x00f0);
    CHECK(pp_in8(PP_SELFST) & SELFST_SIBUSY);
    run(20);
    pp_out8(PP_EEDATA, 0x1234);
    pp_out8(PP_EECMD, 0x0130);
    run(EE_WRITE_USEC + 1);
    pp_out8(PP_EECMD, 0x0230);
    run(EE_READ_USEC + 1);
    CHECK((pp_in8(PP_EEDATA) == 0) && !(pp_in8(PP_SELFST) & SELFST_SIBUSY));
    fp = fopen(NVR_FILE, "rb");
    CHECK(fp == NULL);

    /* No interrupt, whatever pin is chosen, but the queue can be polled. */
    pp_out8(PP_BUSCTL, BUSCTL_ENABLEIRQ | BUSCTL_MEMORYE);
    for (int i = 0; i < 4; i++) {
        pp_out8(PP_INTNUM, wired[i]);
        pp_out8(PP_BUFCFG, BUF_SWINT);
        run(10);
        CHECK(!irqs && (nic->irq < 0));
        CHECK(inw(base8 + 8) == (BUF_SWINT | REG_BUFEVENT));
        CHECK(inw(base8 + 8) == 0);
    }

    /* The low byte of SelfCTL is enough for a reset. */
    outw(base8 + 0xa, PP_SELFCTL);
    outb(base8 + 0xc, SELFCTL_RESET);
    /* It has no EEPROM to load then. */
    CHECK((nic->io_base == base8) && (pp_in8(PP_SELFST) == 0x16));
    CHECK((pp_in8(PP_RXCTL) == 0x0005) && (pp_in8(PP_IA) == 0));
    run(RESET_USEC + 1);
    CHECK(pp_in8(PP_SELFST) & SELFST_INITD);

    /* A write of a byte ends software suspend. */
    pp_out8(PP_SELFCTL, SELFCTL_SUSPEND);
    CHECK((inb(base8 + 0xc) == 0xff) && (inb(base8) == 0xff));
    outb(base8, 0);
    CHECK(!nic->suspended && (pp_in8(PP_ID) == CHIP_ID));
    run(RESET_USEC + 1);

    /* The chip does not answer at 300h once it has another base, which takes
       both halves. Only a reset of the machine brings it back. */
    outw(base8 + 0xa, PP_IOBASE);
    outb(base8 + 0xc, 0x10);
    CHECK(pp_in8(PP_ID) == CHIP_ID);
    pp_out8(PP_IOBASE, 0x0210);
    CHECK(!nic->io_base && !ports[0].base);
    cs8900_reset(nic);
    CHECK(pp_in8(PP_ID) == CHIP_ID);
    stop();
}

/* AN181's example: a frame of 81 bytes. */
static void
test_8bit_transmit(void)
{
    start8();
    outb(base8 + 4, 0xc0);
    outb(base8 + 5, 0x00);
    outb(base8 + 6, 0x51);
    CHECK(!(pp_in8(PP_BUSST) & BUSST_RDY4TX));
    outb(base8 + 7, 0x00);
    CHECK(pp_in8(PP_BUSST) & BUSST_RDY4TX);
    CHECK(pp_in8(PP_TXCMD_RO) == 0x00c9);
    for (int i = 0; i < 81; i++) {
        CHECK(nic->tx_count == !!i);
        outb(base8 + (i & 1), (uint8_t) (i * 3));
    }
    run(200);
    CHECK((sent == 1) && (sent_len == 81));
    for (int i = 0; i < 81; i++)
        CHECK(sent_data[i] == (uint8_t) (i * 3));
    CHECK(pp_in8(PP_TXEVENT) == (TXE_OK | REG_TXEVENT));

    /* The high byte of TxLength counts too. */
    outw(base8 + 4, 0x00c0);
    outw(base8 + 6, 1000);
    CHECK(pp_in8(PP_BUSST) & BUSST_RDY4TX);
    for (int i = 0; i < 500; i++)
        outw(base8, 0x5554);
    run(1000);
    CHECK((sent == 2) && (sent_len == 1000) && !nic->ram_used);
    stop();
}

static void
test_8bit_receive(void)
{
    start8();
    for (int len = 200; len < 202; len++) {
        frame8(len);
        CHECK(pp_in8(PP_RXEVENT) == 0x0504);
        CHECK(header8() == 0x0504);
        CHECK(header8() == len);
        for (int i = 0; i < len; i++)
            CHECK(inb(base8 + (i & 1)) == ((i < 6) ? nic->regs[PP_IA + i] : (uint8_t) (i * 7)));
        CHECK(!nic->ram_used);
        /* The byte that fills up the last word. */
        if (len & 1)
            CHECK(inb(base8 + 1) == 0);
    }

    /* Only the high byte is needed to see that a frame is in. */
    frame8(100);
    frame8(300);
    outw(base8 + 0xa, PP_RXEVENT);
    CHECK(inb(base8 + 0xd) == 0x05);
    CHECK(inb(base8 + 0xc) == 0x04);
    CHECK((header8() == 0x0504) && (header8() == 100));
    /* The low byte of RxCFG is enough to skip one. */
    outw(base8 + 0xa, PP_RXCFG);
    outb(base8 + 0xc, inb(base8 + 0xc) | RXCFG_SKIP_1);
    CHECK(pp_in8(PP_RXCFG) == 0x0003);
    CHECK(pp_in8(PP_RXEVENT) == 0x0504);
    CHECK((header8() == 0x0504) && (header8() == 300));
    pp_out8(PP_RXCFG, RXCFG_SKIP_1);
    CHECK(!nic->ram_used);

    /* Low byte first does not give the status and the length. */
    frame8(0x201);
    CHECK(pp_in8(PP_RXEVENT) == 0x0504);
    CHECK(inw(base8) == 0x0204);
    CHECK(inb(base8) == 0x01);
    /* The high byte of a word stays, */
    for (int i = 0; i < 3; i++)
        CHECK(inb(base8 + 1) == 0x60);
    CHECK(inw(base8) == 0x6000);
    CHECK(inb(base8 + 1) == 0x60);
    /* and low bytes alone are those of the words that follow. */
    CHECK(inb(base8) == 0x11);
    CHECK(inb(base8) == 0x34);
    CHECK(inb(base8 + 1) == 0x56);
    CHECK(inw(base8) == ((uint8_t) (6 * 7) | ((uint8_t) (7 * 7) << 8)));
    stop();
}

/* Each access lets the timers catch up with the CPU before it does anything:
   here the end of a frame, or of an EEPROM command. */
static void
test_catch_up(void)
{
    for (int i = 0; i < 9; i++) {
        start(0x0d00, 0);
        if (i == 8) {
            stop();
            base8 = 0x300;
            start8();
        }
        cycles_late = 1;
        switch (i) {
            case 0:
                cs8900_readw(PORT_PPPTR, nic);
                break;
            case 1:
                cs8900_writew(PORT_PPPTR, 0, nic);
                break;
            case 2:
                cs8900_readb(PORT_DATA0, nic);
                break;
            case 3:
                cs8900_writeb(PORT_PPPTR, 0, nic);
                break;
            case 4:
                cs8900_mem_readw(PP_ID, nic);
                break;
            case 5:
                cs8900_mem_writew(PP_RXCTL, 0, nic);
                break;
            case 6:
                cs8900_mem_writeb(PP_RXCTL, 0, nic);
                break;
            case 7:
                cs8900_mem_readb(PP_RXFRAME, nic);
                break;
            default:
                cs8900_read8(PORT_DATA0, nic);
                CHECK(!cycles_late);
                cycles_late = 1;
                cs8900_write8(PORT_PPPTR, 0, nic);
                break;
        }
        CHECK(!cycles_late);
        stop();
    }
}

/* What makes a card an 8-bit one. */
static void
test_bus_width(void)
{
    CHECK(cs8900a_device.flags == (DEVICE_ISA | DEVICE_ISA16));
    CHECK(tseth10_device.flags == DEVICE_ISA16);

    start(0x0d00, 0x0100);
    CHECK(!nic->eight_bit && (mappings == 1) && (ports[0].inw != NULL) && (ports[0].outw != NULL));
    /* The pointer moves on in 16-bit mode. */
    outw(0x30a, 0x8000 | PP_RXCFG);
    CHECK((inw(0x30c) & REG_NUMBER) == 3);
    CHECK((inw(0x30c) & REG_NUMBER) == 5);
    /* RxStatus is read as a word. */
    frame(200, 0xa1);
    run(400);
    CHECK(irqs && (inw(0x308) == 0x0504) && (inw(0x300) == 0x0504) && (inw(0x300) == 200));
    stop();

    /* A machine without a 16-bit bus. */
    start_timers();
    machine = 1;
    nic     = cs8900_init(&cs8900a_device);
    machine = 0;
    CHECK(nic->eight_bit && !mappings && (ports[0].inw == NULL));
    stop();

    /* The TS-ETH10 has no such setting. */
    start_timers();
    cfg_width = 8;
    nic       = cs8900_init(&tseth10_device);
    cfg_width = 16;
    CHECK(!nic->eight_bit && (ports[0].inw != NULL));
    stop();
}

/* Two of them in one machine. */
static void
test_8bit_cards(void)
{
    cs8900_t *first;

    base8 = 0x300;
    start8();
    first    = nic;
    base8    = 0x320;
    cfg_base = 0x320;
    machine  = 1;
    nic      = cs8900_init(&cs8900a_device);
    machine  = 0;
    cfg_base = 0x300;
    run(RESET_USEC + 1);
    CHECK((pp_in8(PP_ID) == CHIP_ID) && (pp_in8(PP_RXCTL) == 0x0005));
    pp_out8(PP_RXCTL, 0x0185);
    pp_out8(PP_LINECTL, LINECTL_RXON);
    frame8(100);
    CHECK((nic->rx_count == 1) && !first->rx_count);
    base8 = 0x300;
    CHECK((pp_in8(PP_RXCTL) == 0x0d05) && (pp_in8(PP_RXEVENT) == REG_RXEVENT));
    /* One that is moved away does not take the other with it. */
    pp_out8(PP_IOBASE, 0x0320);
    CHECK(!first->io_base && (inb(0x30c) == 0xff));
    base8 = 0x320;
    CHECK((pp_in8(PP_RXCTL) == 0x0185) && (pp_in8(PP_RXEVENT) == (RXE_OK | REG_RXEVENT)));
    cs8900_close(first);
    cs8900_close(nic);
    timer_close();
}

/* A setting for each of the cards that are installed at once. */
static const struct {
    const device_t *device;
    int             instance;
    int             base;
    int             irq;
    int             mac;
} cards[] = {
    { &cs8900a_device, 1, 0x300, 10, 0x111111 },
    { &cs8900a_device, 2, 0x320, 11, 0x222222 },
    { &tseth10_device, 3, 0x310,  5, 0x333333 },
    { &tseth10_device, 4, 0x330,  7, 0x444444 }
};

static cs8900_t *
open_card(int i, int instance)
{
    cs8900_t *dev;

    cfg_base     = cards[i].base;
    cfg_irq      = cards[i].irq;
    cfg_mac      = cards[i].mac;
    cfg_instance = instance;
    dev          = cs8900_init(cards[i].device);
    cfg_base     = 0x300;
    cfg_irq      = 10;
    cfg_mac      = 0x123456;
    cfg_instance = 1;
    return dev;
}

static uint16_t
card_eeprom(int i, uint16_t cmd, uint16_t data)
{
    outw(cards[i].base + PORT_PPPTR, PP_EEDATA);
    outw(cards[i].base + PORT_PPDAT0, data);
    outw(cards[i].base + PORT_PPPTR, PP_EECMD);
    outw(cards[i].base + PORT_PPDAT0, cmd);
    run(EE_WRITE_USEC + 1);
    outw(cards[i].base + PORT_PPPTR, PP_EEDATA);
    return inw(cards[i].base + PORT_PPDAT0);
}

static int
read_file(int i, uint8_t *buf)
{
    char  name[128];
    FILE *fp;
    int   size;

    snprintf(name, sizeof(name), "net_cs8900_test_eeprom_%s_%d.nvr", cards[i].device->internal_name, cards[i].instance);
    fp = fopen(name, "rb");
    if (fp == NULL)
        return 0;
    size = (int) fread(buf, 1, EEPROM_WORDS * 4, fp);
    fclose(fp);
    return size;
}

static void
remove_files(void)
{
    char name[128];

    for (int i = 0; i < 8; i++) {
        snprintf(name, sizeof(name), "net_cs8900_test_eeprom_%s_%d.nvr", (i < 4) ? "cs8900a" : "tseth10", (i & 3) + 1);
        remove(name);
    }
}

/* What a guest writes to the EEPROM of one card is not seen by the others. */
static void
test_cards_at_once(void)
{
    cs8900_t *devs[4];
    uint8_t   files[4][EEPROM_WORDS * 4];
    uint8_t   now[EEPROM_WORDS * 4];

    remove_files();
    start_timers();
    for (int i = 0; i < 4; i++)
        devs[i] = open_card(i, cards[i].instance);
    run(RESET_USEC + 1);

    /* A write to one makes no file but its own, */
    card_eeprom(1, 0x00f0, 0);
    card_eeprom(1, 0x0130, 0xbeef);
    for (int i = 0; i < 4; i++) {
        CHECK(card_eeprom(i, 0x0230, 0) == ((i == 1) ? 0xbeef : 0));
        CHECK(read_file(i, now) == ((i == 1) ? (int) sizeof(now) : 0));
    }
    /* and one to each leaves the files of the others as they are. */
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++)
            read_file(j, files[j]);
        card_eeprom(i, 0x00f0, 0);
        card_eeprom(i, 0x0130, 0x1110 + i);
        for (int j = 0; j < 4; j++) {
            if ((j != i) && ((j < i) || (j == 1)))
                CHECK((read_file(j, now) == sizeof(now)) && !memcmp(now, files[j], sizeof(now)));
            else
                CHECK((read_file(j, now) > 0) == (j == i));
        }
    }
    for (int i = 0; i < 4; i++)
        cs8900_close(devs[i]);
    timer_close();

    /* They have it again, whatever the order. */
    start_timers();
    for (int i = 3; i >= 0; i--)
        devs[i] = open_card(i, cards[i].instance);
    run(RESET_USEC + 1);
    for (int i = 0; i < 4; i++) {
        CHECK(card_eeprom(i, 0x0230, 0) == (0x1110 + i));
        CHECK(card_eeprom(i, 0x0207, 0) == ((cards[i].mac & 0xff) | ((cards[i].mac & 0xff) << 8)));
        cs8900_close(devs[i]);
    }
    timer_close();

    /* A card in the slot of one of its type with other settings starts anew,
       and so does the same one in a slot that had none. */
    start_timers();
    devs[0] = open_card(0, 2);
    devs[1] = open_card(1, 4);
    CHECK((devs[0]->eeprom[0x30] == 0) && (devs[1]->eeprom[0x30] == 0));
    cs8900_close(devs[0]);
    cs8900_close(devs[1]);
    /* With equal settings it is the card that was there. */
    devs[0] = open_card(1, 2);
    devs[1] = open_card(1, 1);
    CHECK((devs[0]->eeprom[0x30] == 0x1111) && (devs[1]->eeprom[0x30] == 0));
    cs8900_close(devs[0]);
    cs8900_close(devs[1]);
    timer_close();
    remove_files();
}

/* A card that is closed leaves no timers behind. */
static void
test_close(void)
{
    int timers = 0;

    start(0x0d00, 0x0100);
    pp_out(PP_EECMD, 0x0200);
    out(PORT_TXCMD, TXCMD_START);
    out(PORT_TXLEN, 1514);
    for (int i = 0; i < 757; i++)
        out(PORT_DATA0, 0x5555);
    frame(1514, 0xa1);
    CHECK(timer_is_enabled(&nic->rx_timer) && timer_is_enabled(&nic->tx_timer) && timer_is_enabled(&nic->si_timer));
    cs8900_close(nic);
    for (const pc_timer_t *t = timer_head; t != NULL; t = t->next)
        timers += (t == &idle[0]) || (t == &idle[1]) ? 1 : 100;
    CHECK(timers == 2);
    timer_close();

    start(0x0d00, 0x0100);
    cs8900_reset(nic);
    CHECK(timer_is_enabled(&nic->reset_timer));
    run(RESET_USEC + 1);
    pp_out(PP_INTNUM, 0);
    pp_out(PP_BUSCTL, BUSCTL_ENABLEIRQ);
    pp_out(PP_BUFCFG, BUF_SWINT);
    CHECK(irqs && (in(PORT_ISQ) == (BUF_SWINT | REG_BUFEVENT)));
    CHECK(timer_is_enabled(&nic->irq_timer));
    cs8900_reset(nic);
    CHECK(timer_is_enabled(&nic->reset_timer) && !timer_is_enabled(&nic->irq_timer));
    timer_on_auto(&nic->irq_timer, INTRQ_LOW_USEC);
    cs8900_close(nic);
    timers = 0;
    for (const pc_timer_t *t = timer_head; t != NULL; t = t->next)
        timers += (t == &idle[0]) || (t == &idle[1]) ? 1 : 100;
    CHECK(timers == 2);
    timer_close();
}

/* What a driver finds after a reset, with every interrupt turned on. */
static void
test_after_reset(void)
{
    static const uint8_t addr[2][6] = {
        { 0x00, 0x60, 0x11, 0x12, 0x34, 0x56 },
        { 0x00, 0xd0, 0x69, 0x12, 0x34, 0x56 }
    };

    for (int i = 0; i < 2; i++) {
        remove(NVR_FILE);
        start_timers();
        nic = cs8900_init(i ? &tseth10_device : &cs8900a_device);
        run(RESET_USEC + 1);
        CHECK(in(PORT_PPPTR) == 0x3000);
        for (int k = 0; k < 6; k += 2)
            CHECK(pp_in(PP_IA + k) == (addr[i][k] | (addr[i][k + 1] << 8)));
        CHECK((pp_in(PP_RXCOUNT) == 0) && (pp_in(PP_BUSST) == 0x0018));
        CHECK(pp_in(PP_INTNUM) == (i ? 2 : 0));
        pp_out(PP_RXCFG, 0x7f00);
        pp_out(PP_TXCFG, 0x8fc0);
        pp_out(PP_BUFCFG, 0xbfc0 & ~BUF_SWINT);
        pp_out(PP_BUSCTL, BUSCTL_ENABLEIRQ);
        CHECK(!irqs && (in(PORT_ISQ) == 0));
        stop();
    }
    remove(NVR_FILE);

    /* Suspended, and woken by a write, at a base of the guest's choice. */
    start(0x0d00, 0);
    pp_out(PP_IOBASE, 0x0340);
    pp_out(PP_SELFCTL, SELFCTL_SUSPEND);
    CHECK((nic->io_base == 0x340) && (cs8900_reg(nic, PP_IOBASE) == 0x340));
    stop();
}

/* A frame goes out as the host writes the next. */
static void
test_transmit_behind(void)
{
    start(0x0d00, 0);
    put(0x00c0, 200, 200);
    put(0x00c0, 300, 20);
    run(500);
    CHECK(sent_is(1, 200, 200) && nic->tx_loading);
    for (int i = 20; i < 300; i += 2)
        out(PORT_DATA0, (uint16_t) ((uint8_t) (i * 3) | ((uint8_t) ((i + 1) * 3) << 8)));
    run(500);
    CHECK(sent_is(2, 300, 300) && !nic->ram_used);

    /* The same in 8-bit mode, through the PacketPage pointer. */
    stop();
    base8 = 0x300;
    start8();
    outw(base8 + 4, 0x00c0);
    outw(base8 + 6, 100);
    for (int i = 0; i < 100; i++) {
        outw(base8 + 0xa, (uint16_t) (PP_TXFRAME + (i & ~1)));
        outb((uint16_t) (base8 + 0xc + (i & 1)), (uint8_t) (i * 3));
    }
    run(200);
    CHECK(sent_is(1, 100, 100));
    /* The command port has nothing of a received frame. */
    pp_out8(PP_RXCTL, 0x0d00);
    frame(100, 0xa1);
    run(200);
    CHECK(pp_in8(PP_RXEVENT) == 0x0504);
    CHECK((inb(base8 + 4) == 0xff) && (inb(base8 + 5) == 0xff));
    CHECK((inb(base8 + 1) == 0x05) && (inb(base8) == 0x04) && (nic->rx_io_pos == 2));
    stop();
}

/* What the host is told of frames that were rejected, or not taken. */
static void
test_receive_reports(void)
{
    static const uint8_t addr[6] = { 0x00, 0x60, 0x11, 0x12, 0x34, 0x56 };

    /* 128 bytes is news by itself. */
    start(0x0d00, 0);
    pp_out(PP_BUFCFG, BUF_RX128);
    frame_to(addr, 1000);
    run(108);
    CHECK(!irqs);
    run(1);
    CHECK(irqs && (in(PORT_ISQ) == (BUF_RX128 | REG_BUFEVENT)));
    stop();

    /* A runt that is not accepted has an event, but nothing to read. */
    start(0x0d00, RXE_RUNT | RXE_OK);
    cs8900_rx_wire(nic, addr, 6, 0, 0);
    run(100);
    CHECK(irqs && (cs8900_mem_readw(PP_RXFRAME, nic) == 0));
    CHECK(in(PORT_ISQ) == (RXE_RUNT | REG_RXEVENT));
    CHECK((in(PORT_ISQ) == 0) && !nic->rx_count);
    /* RxStatus does not pass over a report. */
    cs8900_rx_wire(nic, addr, 6, 0, 0);
    run(100);
    frame_to(addr, 100);
    run(200);
    CHECK(cs8900_mem_readw(PP_RXFRAME, nic) == 0);
    CHECK(in(PORT_ISQ) == (RXE_RUNT | REG_RXEVENT));
    CHECK(cs8900_mem_readw(PP_RXFRAME, nic) == 0x0504);
    pp_out(PP_RXCFG, RXCFG_SKIP_1);
    CHECK(!nic->rx_count);
    /* A frame that was read as it arrived has none, but still its event. */
    pp_out(PP_BUFCFG, BUF_RXDEST);
    frame_to(addr, 100);
    run(20);
    CHECK(pp_in(PP_BUFEVENT) & BUF_RXDEST);
    for (int i = 0; i < 52; i++)
        in(PORT_DATA0);
    run(200);
    CHECK((cs8900_mem_readw(PP_RXFRAME, nic) == 0) && (pp_in(PP_RXEVENT) == 0x0504));
    pp_out(PP_BUFCFG, 0);
    /* With no interrupt, it gives way to the next frame. */
    pp_out(PP_RXCFG, RXE_OK);
    cs8900_rx_wire(nic, addr, 6, 0, 0);
    run(100);
    CHECK(!irqs && (nic->rx_count == 1));
    frame_to(addr, 100);
    run(200);
    CHECK((nic->rx_count == 1) && (in(PORT_ISQ) == 0x0504));
    pp_out(PP_RXCFG, RXCFG_SKIP_1 | RXE_OK);
    CHECK((in(PORT_ISQ) == 0) && !nic->rx_count);

    /* The count of each of two frames. */
    pp_in(PP_RXCOUNT);
    frame_to(addr, 200);
    frame_to(addr, 300);
    run(1000);
    pp_in(PP_RXEVENT);
    CHECK((pp_in(PP_RXCOUNT) == 200) && (pp_in(PP_RXCOUNT) == 300));
    CHECK(pp_in(PP_RXCOUNT) == 0);
    /* The command port is not the data port. */
    cs8900_readb(PORT_TXCMD, nic);
    CHECK(!nic->rx_io_pos);
    pp_out(PP_BUSCTL, BUSCTL_ENABLEIRQ | BUSCTL_RESETRXDMA);
    CHECK(!nic->rx_count);
    frame_to(addr, 200);
    run(300);
    pp_out(PP_BUSCTL, BUSCTL_ENABLEIRQ | BUSCTL_RESETRXDMA);
    CHECK(pp_in(PP_RXCOUNT) == 0);
    stop();
}

/* NetBSD's cs(4) polls SelfST 8888h times for the end of a reset, and FreeBSD's
   15000 times for the EEPROM. On a real bus that lasts, however fast the CPU
   is. */
static void
test_polls(void)
{
    static const int mhz[4] = { 5, 25, 75, 800 };

    for (cfg_width = 16; cfg_width >= 8; cfg_width -= 8) {
        for (int i = 0; i < 8; i++) {
            int      polls = 0;
            uint16_t st;

            start(0, 0);
            CHECK(!timer_is_enabled(&nic->reset_timer));
            TIMER_USEC = (uint64_t) mhz[i / 2] << 32;
            isa_cycles = (mhz[i / 2] < 8) ? 1 : (mhz[i / 2] / 8); /* A bus of 8 MHz. */
            outw(0x300 + PORT_PPPTR, (i & 1) ? PP_EECMD : PP_SELFCTL);
            outw(0x300 + PORT_PPDAT0, (i & 1) ? 0x0200 : SELFCTL_RESET);
            do {
                cycles = 0;
                outw(0x300 + PORT_PPPTR, PP_SELFST);
                st = inw(0x300 + PORT_PPDAT0);
                tsc += 20 - cycles; /* The loop's own instructions, and the bus. */
                while (TIMER_VAL_LESS_THAN_VAL(timer_target, tsc))
                    timer_process();
                polls++;
            } while ((polls < 0x8888) && (!(st & SELFST_INITD) || (st & SELFST_SIBUSY)));
            CHECK((polls > 1) && (polls < ((i & 1) ? 15000 : 0x8888)));
            stop();
        }
    }
    cfg_width = 16;

    /* Every register does, once for each access, but not the data port. */
    for (int i = 0; i < 6; i++) {
        start(0, 0);
        cycles = 0;
        if (i & 1)
            (void) ((i < 4) ? inb(0x300 + PORT_DATA1 + 1) : inw(0x300 + PORT_DATA0));
        else
            (void) ((i == 0) ? inb(0x300 + PORT_TXCMD) : ((i == 2) ? inb(0x300 + PORT_PPDAT1 + 1) : inw(0x300 + PORT_ISQ)));
        CHECK(cycles == ((i & 1) ? 0 : -ISA_CYCLES(8)));
        stop();
    }
}

int
main(void)
{
    remove(NVR_FILE);
    test_receive();
    test_transmit();
    test_arriving();
    test_late_timer();
    test_polls();
    test_after_reset();
    test_transmit_behind();
    test_receive_reports();
    test_rejected();
    test_rx_status();
    test_byte_reads();
    test_odd_words();
    test_eeprom_file();
    test_eeprom();
    test_address_bits();
    test_new_tsc();
    test_reset_rx_dma();
    test_no_interrupt();
    test_final_count();
    test_poll_after_buf_event();
    test_settings();
    test_interrupt_enable();
    test_buffer_full();
    test_rx_miss();
    test_interrupt_pin();
    test_loopback();
    test_reset_busy();
    test_register_bits();
    test_hash_filter();
    test_not_listening();
    test_wire_queue();
    test_receive_lengths();
    test_early_events();
    test_window_order();
    test_transmit_lengths();
    test_early_transmit();
    test_transmit_bids();
    test_transmit_events();
    test_direct_reads();
    test_eeprom_load();
    test_eeprom_commands();
    test_byte_ports();
    test_window();
    test_catch_up();
    for (base8 = 0x300; base8 <= 0x360; base8 += 0x60) {
        test_8bit_registers();
        test_8bit_transmit();
        test_8bit_receive();
    }
    test_8bit_cards();
    test_bus_width();
    test_cards_at_once();
    test_close();

    remove(NVR_FILE);
    if (!failures)
        printf("All CS8900A tests passed\n");
    return !!failures;
}
