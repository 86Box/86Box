/* Register-level tests for the 3C501 emulation. The driver is included
 * directly, with DMA, timers and the network replaced by stubs. */
#include <string.h>
#include <wchar.h>

static void *checked_memcpy(void *dst, const void *src, size_t len);

#undef memcpy /* A macro on some systems. */
#define memcpy checked_memcpy
#include "../../src/network/net_3c501.c"
#undef memcpy

static int          cards_closed;
static int          irq_line;
static int          frames_sent;
static int          last_len;
static uint8_t      last_frame[MAX_FRAME];
static int          failures;
static int          timers_on;
static int          drq;
static int          dma_dir;
static int          dma_count;
static uint8_t      dma_mem[ELNK_BUF_SIZE];
static int          cfg_mac = 0x123456;
static threec501_t *nic;
static netcard_t    card;
static void        *net_priv;
static NETRXCB      net_rx;
static NETSETLINKSTATE net_link;

uint64_t    tsc;
uint64_t    TIMER_USEC = 1ULL << 32;
CPU_DEFINE_TEST_STUB();
int         isa_cycles;

#define CHECK(x)                                                          \
    do {                                                                  \
        if (!(x)) {                                                       \
            printf("%s:%d: check failed: %s\n", __func__, __LINE__, #x); \
            failures++;                                                   \
        }                                                                 \
    } while (0)

void
picint_common(uint16_t num, UNUSED(int level), int set, UNUSED(uint8_t *irq_state))
{
    if (num == (1 << 5))
        irq_line = set;
}

void
network_tx(UNUSED(netcard_t *c), uint8_t *buf, int len)
{
    frames_sent++;
    last_len = len;
    memcpy(last_frame, buf, len);
}

void
timer_enable(pc_timer_t *timer)
{
    /* The limit in timer.h. */
    CHECK(timer->period || ((int64_t) (timer->ts_integer - tsc) <= (int64_t) MAX_USEC64));
    timers_on += !timer_is_enabled(timer);
    timer->flags |= TIMER_ENABLED;
}

void
timer_disable(pc_timer_t *timer)
{
    timers_on -= timer_is_enabled(timer);
    timer->flags &= ~TIMER_ENABLED;
}

void
timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, UNUSED(int start_timer))
{
    memset(timer, 0, sizeof(*timer));
    timer->callback = callback;
    timer->priv     = priv;
}

/* As the real one, this adds to the time of a timer that is on already, or that
 * is in its callback. */
void
timer_on_auto(pc_timer_t *timer, double period)
{
    if (!timer->period && !timer->in_callback)
        timer->ts_integer = tsc;
    timer->ts_integer += (uint64_t) period;
    timer->period = period;
    timer_enable(timer);
}

void
timer_stop(pc_timer_t *timer)
{
    timer_disable(timer);
    timer->period = 0.0;
}

void
netcard_close(UNUSED(netcard_t *c))
{
    cards_closed++;
}

netcard_t *
network_attach(void *drv, UNUSED(uint8_t *mac), NETRXCB rx, NETSETLINKSTATE link)
{
    net_priv = drv;
    net_rx   = rx;
    net_link = link;
    return &card;
}

/* The driver may not use memcpy() on memory that overlaps. */
static void *
checked_memcpy(void *dst, const void *src, size_t len)
{
    uintptr_t d = (uintptr_t) dst;
    uintptr_t s = (uintptr_t) src;

    CHECK((d + len <= s) || (s + len <= d));
    return memmove(dst, src, len);
}

/* clang-format off */
void timer_advance_ex(UNUSED(pc_timer_t *timer), UNUSED(int start)) { }
void io_sethandler(UNUSED(uint16_t base), UNUSED(uint16_t size), UNUSED(uint8_t (*inb)(uint16_t, void *)), UNUSED(uint16_t (*inw)(uint16_t, void *)), UNUSED(uint32_t (*inl)(uint16_t, void *)), UNUSED(void (*outb)(uint16_t, uint8_t, void *)), UNUSED(void (*outw)(uint16_t, uint16_t, void *)), UNUSED(void (*outl)(uint16_t, uint32_t, void *)), UNUSED(void *priv)) { }
int dma_channel_read(UNUSED(int channel)) { return dma_mem[dma_count++]; }
int dma_channel_write(UNUSED(int channel), uint16_t val) { dma_mem[dma_count++] = (uint8_t) val; return 0; }
void dma_set_drq(UNUSED(int channel), int set) { drq = set; }
int dma_mode(UNUSED(int channel)) { return dma_dir; }
uint8_t random_generate(void) { return 0xa5; }
int device_get_config_int(const char *s) { return !strcmp(s, "irq") ? 5 : 1; }
int device_get_config_hex16(UNUSED(const char *s)) { return 0x300; }
int device_get_config_mac(UNUSED(const char *s), UNUSED(int def)) { return cfg_mac; }
void device_set_config_mac(UNUSED(const char *s), int val) { cfg_mac = val; }
/* clang-format on */

static void
run_timer(pc_timer_t *timer)
{
    if (timer_is_enabled(timer) && (timer->ts_integer <= tsc)) {
        timer_disable(timer);
        timer->period      = 0.0;
        timer->in_callback = 1;
        timer->callback(timer->priv);
        timer->in_callback = 0;
    }
}

/* Run the emulated time forward. */
static void
wait_us(int us)
{
    for (; us > 0; us--) {
        tsc++;
        run_timer(&nic->timer_xmit);
        run_timer(&nic->timer_restore);
    }
}

static void
out(int reg, uint8_t val)
{
    threec501_nic_writeb(0x300 + reg, val, nic);
}

static uint8_t
in(int reg)
{
    return threec501_nic_readb(0x300 + reg, nic);
}

static uint8_t frame[1514] = { 0x02, 0x60, 0x8c, 0x12, 0x34, 0x56 };

/* A frame from the network, right now, */
static int
offer(uint8_t *buf, int len)
{
    return net_rx(net_priv, buf, len);
}

/* and after its time on the wire. */
static int
arrive(uint8_t *buf, int len)
{
    wait_us(((MAX(len, 60) + 12) * 8 + 9) / 10);
    return offer(buf, len);
}

static int
set_link(uint32_t state)
{
    return net_link(net_priv, state);
}

#define AUX_SYS  0x01 /* Interrupts on, the buffer for the system, */
#define AUX_XMIT 0x05 /* transmit and then receive, */
#define AUX_RCV  0x09 /* receive, */
#define AUX_LOOP 0x0d /* and loopback. */
#define AUX_DMA  0x60 /* Interrupts and DMA on, and a DMA request. */

static void
start(void)
{
    irq_line = frames_sent = 0;
    nic                    = threec501_nic_init(&threec501_device);
    for (int i = 0; i < 6; i++)
        out(i, frame[i]);
    out(6, 0x20 | 0x80); /* Good frames, for the station or broadcast. */
    out(7, 0x08);        /* Interrupt on success. */
}

static void
load(int len)
{
    out(14, AUX_SYS);
    out(8, (ELNK_BUF_SIZE - len) & 0xff);
    out(9, (ELNK_BUF_SIZE - len) >> 8);
}

static void
stop(void)
{
    cards_closed = 0;
    threec501_nic_close(nic);
    CHECK(cards_closed == 1);
    CHECK(timers_on == 0);
}

static void
test_transmit(void)
{
    start();
    load(60);
    out(14, AUX_XMIT);
    wait_us(50);
    CHECK(frames_sent == 0);
    CHECK(!irq_line);
    CHECK(in(14) & 0x80); /* Transmit busy. */
    wait_us(10);          /* 72 bytes at 10 Mbit/s are 57.6 us. */
    CHECK(frames_sent == 1);
    CHECK(last_len == 60);
    CHECK(irq_line);
    CHECK(!(in(14) & 0x80));
    CHECK(in(1) & 0x08);
    CHECK(!irq_line);
    stop();
}

static void
test_cut_off(void)
{
    /* The system takes the buffer back. */
    start();
    load(1514);
    out(14, AUX_XMIT);
    wait_us(100);
    out(14, AUX_SYS);
    CHECK(timers_on == 0);
    wait_us(2000);
    CHECK(frames_sent == 0);
    CHECK(!irq_line);

    /* And then sends another frame, which takes its full time. */
    load(60);
    out(14, AUX_XMIT);
    wait_us(50);
    CHECK(frames_sent == 0);
    wait_us(10);
    CHECK(frames_sent == 1);
    in(1);

    /* A reset, while it is still held. */
    load(1514);
    out(14, AUX_XMIT);
    wait_us(100);
    out(14, 0x80);
    wait_us(2000);
    CHECK(frames_sent == 1);
    CHECK(!irq_line);
    stop();
}

static void
test_receive(void)
{
    /* Not while the system has the buffer, */
    start();
    out(14, AUX_SYS);
    CHECK(!arrive(frame, 60));
    CHECK(!irq_line);
    CHECK(nic->uRCVBufPtr == 0);

    /* nor while a frame goes out of it. */
    load(1514);
    out(14, AUX_XMIT);
    CHECK(!arrive(frame, 60));
    CHECK(!irq_line);
    wait_us(1200);
    in(1);
    CHECK(!irq_line);

    /* It turns to receiving by itself after that, and stays so if the
     * transmit is selected again. */
    out(14, AUX_XMIT);
    CHECK(arrive(frame, 60));
    CHECK(irq_line);
    CHECK(in(10) == 60);

    /* The frame is still in the buffer once its status has been read. */
    out(14, AUX_SYS);
    CHECK(in(0) & 0x20);
    CHECK(!arrive(frame, 1514));
    CHECK(in(10) == 60);

    out(14, AUX_RCV);
    out(10, 0);
    CHECK(arrive(frame, 1514));
    CHECK(irq_line);

    /* It takes one frame each time, also when its status is read first. */
    in(6);
    CHECK(!arrive(frame, 60));
    CHECK((in(10) | (in(11) << 8)) == 1514);

    /* Selecting reception again is enough for the next one. */
    out(14, AUX_RCV);
    out(10, 0);
    CHECK(arrive(frame, 60));
    CHECK(in(10) == 60);
    in(6);

    /* Going from there straight to a transmit does not leave it receiving. */
    load(1514);
    out(14, AUX_RCV);
    out(14, AUX_XMIT);
    CHECK(!arrive(frame, 60));
    stop();
}

static int
received(void)
{
    return in(10) | (in(11) << 8);
}

/* A frame takes its time on the wire here too, from when the receiver is
 * armed. Drivers clear the pointer and the status after that. */
static void
test_receive_time(void)
{
    static const struct {
        int len;
        int us; /* With the padding of a short frame, preamble and FCS. */
    } sizes[4] = { { 40, 57 }, { 60, 57 }, { 61, 58 }, { 1514, 1220 } };

    start();
    for (int i = 0; i < 4; i++) {
        /* Selected, selected again, and after a transmit. */
        for (int how = 0; how < 3; how++) {
            if (how == 2) {
                load(60);
                out(14, AUX_XMIT);
                for (int us = 0; !irq_line && (us < 100); us++)
                    wait_us(1);
                CHECK(irq_line);
            } else {
                out(14, AUX_SYS);
                out(14, AUX_RCV);
                if (how == 1) {
                    wait_us(2000);
                    out(14, AUX_RCV);
                }
            }
            CHECK(!offer(frame, sizes[i].len));
            out(10, 0);
            in(6);
            in(1);
            wait_us(sizes[i].us - 1);
            CHECK(!offer(frame, sizes[i].len));
            CHECK(!irq_line && (received() == 0));
            wait_us(1);
            CHECK(offer(frame, sizes[i].len));
            CHECK(irq_line && (received() == MAX(sizes[i].len, 60)));
            CHECK(in(6) == 0x30);
        }
    }

    /* It is not deaf if the guest sets the time stamp counter back. */
    out(14, AUX_SYS);
    out(10, 0);
    out(14, AUX_RCV);
    tsc -= 1000;
    CHECK(arrive(frame, 60));
    CHECK(irq_line);
    stop();
}

/* A full-size frame, and what the driver may do as it goes out. */
static void
test_transmit_time(void)
{
    start();
    load(1514);
    out(14, AUX_XMIT);
    wait_us(1219); /* 1526 bytes are 1220.8 us. */
    CHECK(frames_sent == 0);
    wait_us(3);
    CHECK((frames_sent == 1) && (last_len == 1514));
    CHECK((in(8) == 0x00) && (in(9) == 0x08)); /* GP is past the end. */
    in(1);

    /* Selecting the transmit again does not start it over. */
    load(60);
    out(14, AUX_XMIT);
    wait_us(40);
    out(14, AUX_XMIT);
    wait_us(20);
    CHECK(frames_sent == 2);
    in(1);

    /* The interrupt waits for its enable bit. */
    load(60);
    out(14, AUX_XMIT);
    out(14, AUX_XMIT & ~0x01);
    wait_us(60);
    CHECK((frames_sent == 3) && !irq_line);
    out(14, AUX_XMIT);
    CHECK(irq_line);
    in(1);

    /* It is not raised if the driver did not ask for it. */
    out(7, 0x00);
    load(60);
    out(14, AUX_XMIT);
    wait_us(60);
    CHECK((frames_sent == 4) && !irq_line);
    CHECK(in(1) & 0x08);

    /* More than a frame can be is not sent. */
    load(MAX_FRAME + 1);
    out(14, AUX_XMIT);
    wait_us(2000);
    CHECK(frames_sent == 4);
    CHECK(!(in(14) & 0x80) && !(in(1) & 0x08));
    stop();
}

/* Crynwr's driver and NetBSD's read the status up to 20000 times for the end
 * of a transmit. On a real bus that is about 20 ms, however fast the CPU is. */
static void
test_transmit_polled(void)
{
    static const int mhz[3] = { 8, 100, 800 };
    int              polls;

    for (int i = 0; i < 3; i++) {
        TIMER_USEC = (uint64_t) mhz[i] << 32;
        isa_cycles = mhz[i] / 8; /* An 8 MHz bus. */
        start();
        load(1514);
        out(14, AUX_XMIT);
        cycles = 0;
        for (polls = 0; (polls < 20000) && (in(14) & 0x80); polls++) {
            tsc += 15 - cycles; /* The loop's own instructions, and the bus. */
            cycles = 0;
            run_timer(&nic->timer_xmit);
        }
        CHECK((polls > 100) && (polls < 2000));
        CHECK((frames_sent == 1) && (last_len == 1514));
        stop();
    }
    TIMER_USEC = 1ULL << 32;
}

/* A hard reset of the machine, and closing the card, during a transmit. */
static void
test_transmit_stopped(void)
{
    start();
    load(1514);
    out(14, AUX_XMIT);
    wait_us(100);
    elnkR3Reset(nic);
    CHECK(timers_on == 0);
    wait_us(2000);
    CHECK((frames_sent == 0) && !irq_line);
    out(6, 0x20 | 0x80);
    for (int i = 0; i < 6; i++)
        out(i, frame[i]);
    CHECK(!arrive(frame, 60));
    stop();

    start();
    load(1514);
    out(14, AUX_XMIT);
    wait_us(100);
    CHECK(timers_on == 1);
    stop();
    CHECK(frames_sent == 0);
}

/* What does and what does not use up the one frame. */
static void
test_arming(void)
{
    uint8_t other[60] = { 0x02, 0x60, 0x8c, 0x65, 0x43, 0x21 };

    /* A frame for another station does not. */
    start();
    out(14, AUX_RCV);
    CHECK(in(14) & 0x01); /* Receive busy. */
    CHECK(arrive(other, 60));
    CHECK(!irq_line && (received() == 0) && (in(14) & 0x01));
    CHECK(arrive(frame, 60));
    CHECK(irq_line && (received() == 60) && !(in(14) & 0x01));
    CHECK(in(6) == 0x30);
    CHECK(!irq_line && (in(6) & 0x80));

    /* Nor does one that the driver did not ask to be told of. */
    out(14, AUX_SYS);
    out(10, 0);
    out(6, 0x80);
    out(14, AUX_RCV);
    CHECK(arrive(frame, 60));
    CHECK(!irq_line && (in(14) & 0x01));
    out(6, 0x20 | 0x80);
    out(10, 0);
    CHECK(arrive(frame, 60));
    CHECK(irq_line);
    in(6);

    /* Nor is one taken before the status of the last one is read. */
    out(10, 0);
    out(14, AUX_RCV);
    CHECK(arrive(frame, 60));
    out(14, AUX_SYS);
    out(10, 0);
    out(14, AUX_RCV);
    CHECK(!arrive(frame, 60) && (received() == 0));
    in(6);
    CHECK(arrive(frame, 60) && (received() == 60));
    in(6);

    /* A software reset takes the buffer from the receiver. */
    out(14, AUX_RCV);
    out(14, 0x80);
    out(14, 0x80 | AUX_RCV); /* This does nothing during the reset. */
    out(14, 0x00);
    out(6, 0x20 | 0x80);
    CHECK(!arrive(frame, 60));
    out(14, AUX_RCV);
    CHECK(arrive(frame, 60));
    in(6);

    /* It takes nothing while it is held in reset. */
    out(10, 0);
    out(14, AUX_RCV);
    out(14, 0x80);
    CHECK(!arrive(frame, 60));
    CHECK(!irq_line && (received() == 0));

    /* A hard reset takes the buffer away as well. */
    out(14, 0x00);
    out(14, AUX_RCV);
    elnkR3Reset(nic);
    for (int i = 0; i < 6; i++)
        out(i, frame[i]);
    out(6, 0x20 | 0x80);
    CHECK(!arrive(frame, 60));
    out(14, AUX_RCV);
    CHECK(arrive(frame, 60));
    stop();
}

static void
test_address_filter(void)
{
    static const struct {
        uint8_t mode;
        uint8_t takes[4]; /* own, broadcast, multicast, other */
    } modes[4] = {
        { 0x00, { 0, 0, 0, 0 } },
        { 0x40, { 1, 1, 1, 1 } },
        { 0x80, { 1, 1, 0, 0 } },
        { 0xc0, { 1, 1, 1, 0 } }  /* A broadcast is a multicast too. */
    };
    static const uint8_t addr[4][6] = {
        { 0x02, 0x60, 0x8c, 0x12, 0x34, 0x56 },
        { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff },
        { 0x01, 0x00, 0x5e, 0x00, 0x00, 0x01 },
        { 0x02, 0x60, 0x8c, 0x65, 0x43, 0x21 }
    };
    uint8_t buf[60] = { 0 };

    start();
    for (int m = 0; m < 4; m++) {
        for (int a = 0; a < 4; a++) {
            memcpy(buf, addr[a], 6);
            out(6, 0x20 | modes[m].mode);
            out(14, AUX_SYS);
            out(10, 0);
            out(14, AUX_RCV);
            arrive(buf, 60);
            CHECK(irq_line == modes[m].takes[a]);
            CHECK(received() == (modes[m].takes[a] ? 60 : 0));
            in(6);
        }
    }
    stop();
}

static void
test_frame_data(void)
{
    uint8_t buf[100];

    for (int i = 0; i < 100; i++)
        buf[i] = (uint8_t) (i + 1);
    memcpy(buf, frame, 6);

    /* A frame that is read out of the buffer, by bytes and words. */
    start();
    out(14, AUX_RCV);
    CHECK(arrive(buf, 100));
    CHECK(received() == 100);
    out(14, AUX_SYS);
    threec501_nic_writew(0x308, 0, nic);
    for (int i = 0; i < 100; i++)
        CHECK(in(15) == buf[i]);
    CHECK(threec501_nic_readw(0x308, nic) == 100);
    in(6);

    /* A short one is padded with zeroes. */
    out(8, 40);
    out(9, 0);
    for (int i = 0; i < 20; i++)
        out(15, 0xee);
    out(10, 0);
    out(14, AUX_RCV);
    CHECK(arrive(buf, 40));
    CHECK(received() == 60);
    out(14, AUX_SYS);
    out(8, 39);
    out(9, 0);
    CHECK(in(15) == 40);
    for (int i = 40; i < 60; i++)
        CHECK(in(15) == 0);
    in(6);

    /* One that does not fit is an overflow. */
    out(6, 0x01 | 0x80);
    out(14, AUX_RCV);
    nic->uRCVBufPtr = ELNK_BUF_SIZE - 50;
    CHECK(arrive(buf, 100));
    CHECK(irq_line && (in(6) == 0x01));

    /* The driver writes a frame, and it is sent as it is. */
    load(100);
    for (int i = 0; i < 100; i++)
        out(15, buf[i]);
    load(100);
    out(14, AUX_XMIT);
    out(15, 0xee); /* The buffer is not the system's now. */
    wait_us(100);
    CHECK((last_len == 100) && !memcmp(last_frame, buf, 100));

    /* The buffer survives a software reset. */
    out(14, 0x80);
    out(14, 0x00);
    load(100);
    CHECK(in(15) == buf[0]);
    stop();
}

/* A frame that is looped back moves within the packet buffer. A long one
 * overlaps itself. */
static void
test_loopback_long(void)
{
    static const int sizes[4] = { 1024, 1025, 1514, 1518 };

    start();
    out(6, 0x20 | 0x40);
    for (int i = 0; i < 4; i++) {
        int bad = 0;

        load(sizes[i]);
        for (int j = 0; j < sizes[i]; j++)
            out(15, (j * 7) ^ (j >> 8));
        load(sizes[i]);
        out(10, 0);
        out(14, AUX_LOOP);
        CHECK((in(1) & 0x08) && irq_line);
        CHECK(received() == sizes[i]);
        CHECK(in(6) == 0x30);
        out(14, AUX_SYS);
        out(8, 0);
        out(9, 0);
        for (int j = 0; j < sizes[i]; j++)
            bad += in(15) != (uint8_t) ((j * 7) ^ (j >> 8));
        CHECK(!bad);
    }
    stop();
}

/* Loopback is immediate, and does not go out. */
static void
test_loopback(void)
{
    start();
    load(100);
    for (int i = 0; i < 100; i++)
        out(15, (i < 6) ? frame[i] : (uint8_t) i);
    load(100);
    out(14, AUX_LOOP);
    CHECK((timers_on == 0) && (frames_sent == 0));
    CHECK(irq_line && !(in(14) & 0x81));
    CHECK(received() == 100);
    CHECK((in(1) & 0x08) && (in(6) & 0x20) && !irq_line);
    CHECK(!arrive(frame, 60)); /* It was the one frame. */
    out(14, AUX_SYS);
    out(8, 99);
    out(9, 0);
    CHECK(in(15) == 99);
    stop();
}

/* What is wrong with a frame that is looped back shows in its status, in every
 * address mode, with a cable or without one. */
static void
test_loopback_errors(void)
{
    static const struct {
        int     len;
        uint8_t bad_fcs;
        uint8_t status;
    } sent[4] = {
        { 60, 0x00, 0x30 }, /* A good frame, */
        { 59, 0x00, 0x18 }, /* one that is too short, */
        { 60, 0x02, 0x12 }, /* one with a bad FCS, */
        { 59, 0x02, 0x1a }  /* and one with both. */
    };

    for (int down = 0; down < 2; down++) {
        start();
        if (down)
            set_link(NET_LINK_DOWN);
        for (int mode = 0x40; mode <= 0xc0; mode += 0x40) {
            for (int i = 0; i < 4; i++) {
                out(6, 0x20 | 0x08 | 0x02 | mode);
                load(sent[i].len);
                for (int j = 0; j < sent[i].len; j++)
                    out(15, frame[j]);
                load(sent[i].len);
                out(10, 0);
                out(14, AUX_LOOP | sent[i].bad_fcs);
                CHECK((in(1) & 0x08) && irq_line);
                CHECK(received() == sent[i].len);
                CHECK(in(6) == sent[i].status);
            }
        }
        CHECK(frames_sent == 0);
        stop();
    }
}

/* A short frame from the network is padded, and never has a bad FCS. */
static void
test_short_frame(void)
{
    start();
    for (int mode = 0x40; mode <= 0xc0; mode += 0x40) {
        out(6, 0x20 | 0x08 | 0x02 | mode);
        out(14, AUX_SYS);
        out(10, 0);
        out(14, AUX_RCV | 0x02);
        CHECK(arrive(frame, 40));
        CHECK(irq_line && (received() == 60));
        CHECK(in(6) == 0x30);
    }

    /* Also if it comes in loopback mode, after a frame that was not for us. */
    load(60);
    out(15, 0x04);
    load(60);
    out(10, 0);
    out(14, AUX_LOOP | 0x02);
    CHECK((in(1) & 0x08) && !irq_line && (received() == 0));
    CHECK(arrive(frame, 40));
    CHECK(irq_line && (received() == 60));
    CHECK(in(6) == 0x30);

    /* None comes without a cable. */
    set_link(NET_LINK_DOWN);
    for (int mode = 0x40; mode <= 0xc0; mode += 0x40) {
        out(6, 0x20 | mode);
        out(14, AUX_SYS);
        out(10, 0);
        out(14, AUX_RCV);
        CHECK(!arrive(frame, 40));
        CHECK(!irq_line && (received() == 0));
    }
    stop();
}

static void
test_dma(void)
{
    start();
    for (int i = 0; i < 100; i++)
        dma_mem[i] = (uint8_t) (i ^ 0x5a);
    dma_dir   = 0x08; /* From memory to the card. */
    dma_count = 0;
    load(100);
    out(14, AUX_DMA);
    CHECK((dma_count == 100) && !drq && irq_line);
    CHECK((in(14) & 0x30) == 0x30); /* Done, and still requested. */
    out(14, AUX_SYS);
    CHECK(!irq_line && !(in(14) & 0x30));
    load(100);
    out(14, AUX_XMIT);
    wait_us(100);
    CHECK((last_len == 100) && !memcmp(last_frame, dma_mem, 100));
    in(1);

    memset(dma_mem, 0, sizeof(dma_mem));
    dma_dir   = 0x04; /* And back. */
    dma_count = 0;
    load(100);
    out(14, AUX_DMA);
    CHECK((dma_count == 100) && !memcmp(last_frame, dma_mem, 100));
    stop();
}

static void
test_link(void)
{
    /* Without a cable, a transmit takes its time and ends in a collision. */
    start();
    CHECK(!set_link(NET_LINK_DOWN));
    out(7, 0x02);
    load(60);
    out(14, AUX_XMIT);
    wait_us(50);
    CHECK(!irq_line);
    wait_us(10);
    CHECK(irq_line && (in(1) == 0x02) && (frames_sent == 0));
    CHECK(!arrive(frame, 60));

    /* It works again a while after the cable is back. */
    set_link(0);
    CHECK(!arrive(frame, 60));
    wait_us(12000000);
    CHECK(arrive(frame, 60));
    in(6);

    CHECK(set_link(NET_LINK_TEMP_DOWN));
    out(14, AUX_RCV);
    CHECK(!arrive(frame, 60));
    wait_us(12000000);
    CHECK(arrive(frame, 60));
    stop();

    /* Closing the card before that. */
    start();
    set_link(NET_LINK_TEMP_DOWN);
    CHECK(timers_on == 1);
    stop();
}

/* Every transmit without a cable ends in a collision, and every sixteenth says
 * so, which is where drivers stop trying. */
static void
test_no_cable(void)
{
    start();
    set_link(NET_LINK_DOWN);
    out(7, 0x06);
    for (int i = 1; i <= 40; i++) {
        load(60);
        out(14, AUX_XMIT);
        wait_us(58);
        CHECK(irq_line && !(in(14) & 0x80));
        CHECK(in(1) == ((i % 16) ? 0x02 : 0x06));
    }
    CHECK(frames_sent == 0);

    /* Everything works once it is back. */
    set_link(0);
    wait_us(12000000);
    out(7, 0x08);
    load(60);
    out(14, AUX_XMIT);
    wait_us(58);
    CHECK((frames_sent == 1) && irq_line && (in(1) == 0x08));
    CHECK(arrive(frame, 60));
    CHECK(irq_line);
    stop();
}

/* Run the time until the link is up, and return how long that takes in ms. */
static int
link_wait(void)
{
    int ms = 0;

    for (; !elnkIsLinkUp(nic) && (ms < 20000); ms++)
        wait_us(1000);
    return ms;
}

/* The link comes up 5 s after the cable is back, if the guest sees that it was
 * out, and 6 s later if it does not. */
static void
test_link_wait(void)
{
    start();
    set_link(NET_LINK_DOWN);
    set_link(0);
    CHECK(link_wait() == 11000);

    /* It starts again if the cable is out for a moment, */
    set_link(NET_LINK_DOWN);
    set_link(0);
    wait_us(3000000);
    set_link(NET_LINK_DOWN);
    set_link(0);
    CHECK(link_wait() == 11000);

    /* or if the network connection is changed. */
    set_link(NET_LINK_TEMP_DOWN);
    wait_us(3000000);
    set_link(NET_LINK_TEMP_DOWN);
    CHECK(link_wait() == 11000);

    /* The guest sees it with its fourth transmit. */
    set_link(NET_LINK_DOWN);
    set_link(0);
    for (int i = 0; i < 4; i++) {
        load(60);
        out(14, AUX_XMIT);
        wait_us(250);
        CHECK(in(1) & 0x02);
    }
    CHECK(link_wait() == 4999);

    /* A reset in the wait does not change the next one. */
    set_link(NET_LINK_DOWN);
    set_link(0);
    wait_us(3000000);
    elnkR3Reset(nic);
    CHECK(link_wait() == 0);
    set_link(NET_LINK_DOWN);
    set_link(0);
    CHECK(link_wait() == 11000);
    stop();
}

/* Set the card up as a driver does after a reset, and take a frame. */
static int
receives(void)
{
    for (int i = 0; i < 6; i++)
        out(i, frame[i]);
    out(6, 0x20 | 0x80);
    out(14, AUX_SYS);
    out(10, 0);
    out(14, AUX_RCV);
    arrive(frame, 60);
    return (received() == 60) && (in(6) == 0x30);
}

/* A reset of the machine while the link is coming back up. */
static void
test_link_reset(void)
{
    /* It is up at once, and stays so. */
    start();
    set_link(NET_LINK_DOWN);
    set_link(0);
    wait_us(1000000);
    CHECK(!receives() && (timers_on == 1));
    elnkR3Reset(nic);
    CHECK(timers_on == 0);
    CHECK(receives());
    load(60);
    out(14, AUX_XMIT);
    wait_us(60);
    CHECK((frames_sent == 1) && (in(1) & 0x08));
    wait_us(12000000);
    CHECK(receives());

    /* The next time the cable is out works as before. */
    set_link(NET_LINK_DOWN);
    CHECK(!receives());
    set_link(0);
    CHECK(!receives());
    wait_us(12000000);
    CHECK(receives());
    stop();

    /* The card can be closed right after the reset. */
    start();
    set_link(NET_LINK_TEMP_DOWN);
    elnkR3Reset(nic);
    stop();

    /* A reset does not put the cable back, */
    start();
    set_link(NET_LINK_DOWN);
    elnkR3Reset(nic);
    CHECK(!receives());
    load(60);
    out(14, AUX_XMIT);
    wait_us(60);
    CHECK((frames_sent == 0) && (in(1) == 0x02));
    stop();

    /* nor if it was in for a moment. */
    start();
    set_link(NET_LINK_DOWN);
    set_link(0);
    set_link(NET_LINK_DOWN);
    elnkR3Reset(nic);
    CHECK(!receives());
    stop();

    /* It leaves a link that is up alone. */
    start();
    elnkR3Reset(nic);
    CHECK(timers_on == 0);
    CHECK(receives());
    stop();
}

static void
test_address_prom(void)
{
    static const uint8_t made[6] = { 0x02, 0x60, 0x8c, 0xa5, 0xa5, 0xa5 };

    start();
    out(9, 0);
    for (int i = 0; i < 6; i++) {
        out(8, i);
        CHECK((in(12) == frame[i]) && (in(13) == frame[i]));
    }
    stop();

    /* One is made up if there is none in the settings. */
    cfg_mac = -1;
    start();
    CHECK(cfg_mac == 0xa5a5a5);
    for (int i = 0; i < 6; i++) {
        out(8, i);
        CHECK(in(12) == made[i]);
    }
    stop();
    cfg_mac = 0x123456;
}

int
main(void)
{
    test_transmit();
    test_transmit_time();
    test_transmit_polled();
    test_transmit_stopped();
    test_cut_off();
    test_receive();
    test_receive_time();
    test_arming();
    test_address_filter();
    test_frame_data();
    test_loopback();
    test_loopback_long();
    test_loopback_errors();
    test_short_frame();
    test_dma();
    test_link();
    test_no_cable();
    test_link_wait();
    test_link_reset();
    test_address_prom();

    if (!failures)
        printf("All 3C501 tests passed\n");
    return !!failures;
}
