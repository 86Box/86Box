/* Robotron ASK with its Z80 SIO. The SIO and the 8255 are the real ones;
   timers, interrupts and the I/O bus are replaced here. */
#include "../../src/device/serial_board_ask.c"

#include <stdio.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(1); \
    } \
} while (0)

#define SIO_A_DATA 0x3e0
#define SIO_B_DATA 0x3e1
#define SIO_A_CTRL 0x3e2
#define SIO_B_CTRL 0x3e3
#define PIT_CTR0   0x3e4
#define PIT_CTR1   0x3e5
#define PIT_CTRL   0x3e7
#define PPI_A      0x3e8
#define PPI_B      0x3e9
#define PPI_C      0x3ea
#define PPI_CTRL   0x3eb
#define IACK       0x3ec

static pc_timer_t *timers[8];
static int         timer_count;
static uint16_t    irqs;
static int         adapters_config = ASK_PRIMARY;
static uint16_t    trapped[4];
static int         trapped_count;
static void       *boards[2];
static uint16_t    bases[2];
static int         board_count;
static uint8_t     sent[64];
static int         sent_count;
static uint8_t     host[64];
static int         host_count;
static int         host_pos;
static uint32_t    host_lines;
static uint32_t    host_control;
static int         host_baud;
static int         host_bits;
static int         host_parity;
static int         host_stop;

uint64_t   TIMER_USEC = 1ULL << 32; /* one tick per microsecond */
uint64_t   tsc;
ser_port_t com_ports[SERIAL_PORTS];

void timer_enable(pc_timer_t *timer) { timer->flags |= TIMER_ENABLED; }
void timer_disable(pc_timer_t *timer) { timer->flags &= ~TIMER_ENABLED; }
void timer_process(void) { }

void
timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, UNUSED(int start))
{
    CHECK(timer_count < 8);
    memset(timer, 0, sizeof(*timer));
    timer->callback       = callback;
    timer->priv           = priv;
    timers[timer_count++] = timer;
}

void
picint_common(uint16_t num, int level, int set, UNUSED(uint8_t *irq_state))
{
    CHECK(!level);
    if (set)
        irqs |= num;
    else
        irqs &= ~num;
}

void *device_add_inst(const device_t *dev, UNUSED(int inst)) { return dev->init(dev); }

int
device_get_config_int(const char *name)
{
    CHECK(!strcmp(name, "adapters"));
    return adapters_config;
}

int
ec1834_iochck_range(uint16_t base, uint16_t size)
{
    if (size) {
        CHECK((size == 8) && (trapped_count < 4));
        trapped[trapped_count++] = base;
    }
    return 1;
}

void
serial_endpoint_init(serial_endpoint_t *ep, void *chip, const serial_port_ops_t *ops)
{
    memset(ep, 0, sizeof(*ep));
    ep->chip = chip;
    ep->ops  = ops;
}

void
io_sethandler(uint16_t base, uint16_t size,
              uint8_t (*rb)(uint16_t, void *), UNUSED(uint16_t (*rw)(uint16_t, void *)),
              UNUSED(uint32_t (*rl)(uint16_t, void *)), void (*wb)(uint16_t, uint8_t, void *),
              UNUSED(void (*ww)(uint16_t, uint16_t, void *)), UNUSED(void (*wl)(uint16_t, uint32_t, void *)),
              void *priv)
{
    CHECK((size == 13) && (rb == ask_read) && (wb == ask_write) && (board_count < 2));
    bases[board_count]    = base;
    boards[board_count++] = priv;
}

static uint8_t in(uint16_t port) { return ask_read(port, boards[0]); }
static void    out(uint16_t port, uint8_t val) { ask_write(port, val, boards[0]); }

static void
run_us(uint64_t us)
{
    while (us--) {
        tsc++;
        for (int i = 0; i < timer_count; i++) {
            if (timer_is_enabled(timers[i]) && ((int64_t) (tsc - timers[i]->ts_integer) >= 0)) {
                timer_disable(timers[i]);
                timers[i]->callback(timers[i]->priv);
            }
        }
    }
}

/* Host side */

static int host_read(UNUSED(void *priv)) { return (host_pos < host_count) ? host[host_pos++] : -1; }
static void host_ctl(UNUSED(void *priv), uint32_t flags) { host_control = flags; }
static uint32_t host_status(UNUSED(void *priv)) { return host_lines; }

static void
host_write(UNUSED(void *priv), uint8_t val)
{
    CHECK(sent_count < 64);
    sent[sent_count++] = val;
}

static void
host_format(UNUSED(void *priv), int baud, int bits, int parity, int stop)
{
    host_baud   = baud;
    host_bits   = bits;
    host_parity = parity;
    host_stop   = stop;
}

static const serial_backend_t backend = {
    .read_byte  = host_read,
    .write_byte = host_write,
    .status     = host_status,
    .control    = host_ctl,
    .set_format = host_format
};

static ask_t *
start(int config)
{
    ask_t *dev;

    timer_count = trapped_count = board_count = sent_count = host_count = host_pos = 0;
    irqs = 0;
    host_lines = CHAR_COM_CTS | CHAR_COM_DSR | CHAR_COM_DCD;
    for (int i = 0; i < SERIAL_MAX; i++) {
        com_ports[i].enabled = 1;
        com_ports[i].ep      = NULL;
    }
    adapters_config = config;
    dev             = (ask_t *) ask_init(&robotron_ask_device);

    return dev;
}

static void
stop(ask_t *dev)
{
    ask_adapter_t adapter[2] = { dev->adapter[0], dev->adapter[1] };

    ask_close(dev);
    for (int i = 0; i < SERIAL_MAX; i++)
        CHECK(com_ports[i].ep == NULL);
    CHECK(!irqs);
    for (int i = 0; i < 2; i++) {
        if (adapter[i].base) {
            z80sio_device.close(adapter[i].sio);
            i8255_device.close(adapter[i].ppi);
        }
    }
}

static void
attach(int port)
{
    com_ports[port].ep->be = &backend;
    com_ports[port].ep->on_attach(com_ports[port].ep->chip);
}

static void
wr(uint16_t ctrl, uint8_t reg, uint8_t val)
{
    out(ctrl, reg);
    out(ctrl, val);
}

static uint8_t
rr(uint16_t ctrl, uint8_t reg)
{
    out(ctrl, reg);
    return in(ctrl);
}

/* 9600 baud, 8N1 on both channels */
static void
setup(uint8_t port_c)
{
    out(PPI_CTRL, 0x98);
    out(PPI_C, port_c);
    out(PPI_B, 0x53);
    out(PPI_B, 0x43);
    out(PIT_CTRL, 0x36);
    out(PIT_CTR0, 12);
    out(PIT_CTR0, 0);
    out(PIT_CTRL, 0x76);
    out(PIT_CTR1, 12);
    out(PIT_CTR1, 0);
    for (uint16_t ctrl = SIO_A_CTRL; ctrl <= SIO_B_CTRL; ctrl++) {
        out(ctrl, 0x18);
        wr(ctrl, 4, 0x44);
        wr(ctrl, 3, 0xc1);
        wr(ctrl, 5, 0xea);
    }
}

static void
test_reset_and_config(void)
{
    ask_t *dev = start(ASK_PRIMARY);

    CHECK((board_count == 1) && (bases[0] == 0x3e0));
    CHECK((trapped_count == 2) && (trapped[0] == 0x3f8) && (trapped[1] == 0x2f8));
    CHECK(com_ports[0].ep && com_ports[1].ep && !com_ports[2].ep && !com_ports[3].ep);
    /* Port B floats high, which holds the SIO in reset. */
    CHECK(in(SIO_A_CTRL) == 0xff);
    CHECK(in(IACK) == 0xff);
    stop(dev);

    dev = start(ASK_SECONDARY);
    CHECK((board_count == 1) && (bases[0] == 0x2e0));
    CHECK((trapped_count == 1) && (trapped[0] == 0x2f8));
    CHECK(!com_ports[0].ep && !com_ports[1].ep && com_ports[2].ep && com_ports[3].ep);
    stop(dev);

    dev = start(ASK_PRIMARY | ASK_SECONDARY);
    CHECK((board_count == 2) && (bases[0] == 0x3e0) && (bases[1] == 0x2e0));
    CHECK((trapped_count == 2) && com_ports[0].ep && com_ports[3].ep);
    stop(dev);
}

/* What ASKORG does to find an adapter */
static void
test_detection(void)
{
    ask_t *dev = start(ASK_PRIMARY);

    out(PPI_CTRL, 0x98);
    out(PPI_C, 0x0d);
    out(PPI_B, 0x10);
    out(PPI_B, 0x40);
    out(PPI_B, 0x41);
    CHECK(in(PPI_A) & PA_DCDA_N);
    out(PPI_B, 0x40);
    CHECK(!(in(PPI_A) & PA_DCDA_N));
    out(PPI_B, 0x42);
    CHECK(in(PPI_A) & PA_RIA_N);
    stop(dev);
}

static void
test_loopback(void)
{
    ask_t *dev = start(ASK_PRIMARY);

    attach(0);
    setup(0x0d);

    /* RTS to CTS, DTR to DSR */
    out(SIO_A_CTRL, 0x10);
    CHECK((in(PPI_A) & (PA_CTSA_N | PA_DSRA_N)) == 0);
    CHECK(rr(SIO_A_CTRL, 0) & 0x20);
    wr(SIO_A_CTRL, 5, 0x68);
    CHECK((in(PPI_A) & (PA_CTSA_N | PA_DSRA_N)) == (PA_CTSA_N | PA_DSRA_N));
    CHECK(!(in(PPI_C) & PC_DSRB_N));
    CHECK(host_control == 0);

    out(SIO_A_DATA, 0xa5);
    out(SIO_B_DATA, 0x5a);
    CHECK(!(rr(SIO_A_CTRL, 1) & 1)); /* not all sent */
    CHECK(rr(SIO_A_CTRL, 0) & 4);    /* but the buffer is free again */
    run_us(900);
    CHECK(!(in(SIO_A_CTRL) & 1));
    run_us(300); /* 10 bits take 1.04 ms */
    CHECK((in(SIO_A_CTRL) & 1) && (in(SIO_B_CTRL) & 1));
    CHECK(rr(SIO_A_CTRL, 1) & 1);
    CHECK((in(SIO_A_DATA) == 0xa5) && (in(SIO_B_DATA) == 0x5a));
    CHECK(!(in(SIO_A_CTRL) & 1));
    CHECK(sent_count == 0);

    /* The fourth character in the FIFO is an overrun and replaces the third. */
    for (int i = 1; i <= 4; i++) {
        out(SIO_A_DATA, i);
        run_us(1200);
    }
    CHECK(rr(SIO_A_CTRL, 1) & 0x20);
    CHECK((in(SIO_A_DATA) == 1) && (in(SIO_A_DATA) == 2) && (in(SIO_A_DATA) == 4));
    CHECK(rr(SIO_A_CTRL, 1) & 0x20);
    out(SIO_A_CTRL, 0x30);
    CHECK(!(rr(SIO_A_CTRL, 1) & 0x20));
    stop(dev);
}

static void
test_host(void)
{
    ask_t *dev = start(ASK_PRIMARY);

    attach(0);
    setup(0x01);
    CHECK((host_baud == 9600) && (host_bits == 8) && (host_parity == 0) && (host_stop == 1));
    CHECK(host_control == (CHAR_COM_DTR | CHAR_COM_RTS));

    out(SIO_A_DATA, 'E');
    out(SIO_A_DATA, 'C');
    CHECK(!(in(SIO_A_CTRL) & 4));
    run_us(1100);
    CHECK((sent_count == 1) && (in(SIO_A_CTRL) & 4));
    run_us(1100);
    CHECK((sent_count == 2) && (sent[0] == 'E') && (sent[1] == 'C'));

    /* Characters stay with the host while the FIFO is full. */
    memcpy(host, "18341834", 8);
    host_count = 8;
    run_us(12000);
    CHECK(host_pos == 3);
    for (int i = 0; i < 8; i++) {
        CHECK(in(SIO_A_CTRL) & 1);
        CHECK(in(SIO_A_DATA) == host[i]);
        run_us(1200);
    }
    CHECK(!(rr(SIO_A_CTRL, 1) & 0x20));

    /* 7E2 with 2400 baud */
    out(PIT_CTR0, 48);
    out(PIT_CTR0, 0);
    wr(SIO_A_CTRL, 4, 0x4f);
    wr(SIO_A_CTRL, 5, 0xaa);
    CHECK((host_baud == 2400) && (host_bits == 7) && (host_parity == CHAR_COM_PARITY_EVEN) && (host_stop == 2));

    /* A change of a line stays latched until it is reset. */
    out(SIO_A_CTRL, 0x10);
    CHECK(in(SIO_A_CTRL) & 0x08);
    host_lines = CHAR_COM_CTS;
    run_us(6000);
    host_lines = CHAR_COM_CTS | CHAR_COM_DCD;
    run_us(6000);
    CHECK(!(in(SIO_A_CTRL) & 0x08));
    CHECK(!(in(PPI_A) & PA_DCDA_N) && (in(PPI_A) & PA_DSRA_N));
    out(SIO_A_CTRL, 0x10);
    CHECK(in(SIO_A_CTRL) & 0x08);

    /* Without the internal clock channel A stands still. */
    out(PPI_C, 0x00);
    out(SIO_A_DATA, 'x');
    run_us(10000);
    CHECK(sent_count == 2);
    stop(dev);
}

static void
test_interrupts(void)
{
    ask_t *dev = start(ASK_PRIMARY);

    setup(0x05);
    wr(SIO_B_CTRL, 2, 0x00);
    wr(SIO_B_CTRL, 1, 0x1c);
    wr(SIO_A_CTRL, 1, 0x1a);
    CHECK(!irqs);
    CHECK(rr(SIO_B_CTRL, 2) == 0x06); /* nothing pending */

    out(SIO_A_DATA, 1);
    CHECK(irqs == (1 << 4));
    CHECK(in(IACK) == 0x08); /* A, transmit buffer empty */
    CHECK(!irqs);
    out(SIO_A_CTRL, 0x28);
    out(SIO_A_CTRL, 0x38);
    CHECK(!irqs);

    /* A comes before B; B waits for the end of A's interrupt. */
    out(SIO_B_DATA, 2);
    run_us(1200);
    CHECK(irqs && (in(SIO_A_CTRL) & 2));
    CHECK(rr(SIO_B_CTRL, 2) == 0x0c);
    CHECK(in(IACK) == 0x0c); /* A, character received */
    CHECK(in(SIO_A_DATA) == 1);
    CHECK(!irqs);
    out(SIO_A_CTRL, 0x38);
    CHECK(irqs);
    CHECK(in(IACK) == 0x04); /* B, character received */
    CHECK(in(SIO_B_DATA) == 2);
    out(SIO_A_CTRL, 0x38);
    CHECK(!irqs && (in(IACK) == 0xff));

    /* Port C can cut the interrupt off. */
    out(SIO_A_DATA, 3);
    CHECK(irqs);
    out(PPI_C, 0x0d);
    CHECK(!irqs);
    out(PPI_C, 0x05);
    CHECK(irqs);
    out(SIO_A_CTRL, 0x28);
    CHECK(!irqs);

    /* Reset by port B */
    run_us(1200);
    CHECK(irqs);
    out(PPI_B, 0x53);
    CHECK(!irqs && (in(SIO_A_CTRL) == 0xff));
    stop(dev);
}

static void
test_counters(void)
{
    ask_t   *dev = start(ASK_PRIMARY);
    int      high = 0;
    uint16_t val;

    out(PPI_CTRL, 0x98);
    out(PPI_C, 0x09);
    out(PPI_B, 0x43);

    /* 1.8432 MHz / 18432 = 100 Hz */
    out(PIT_CTRL, 0x76);
    out(PIT_CTR1, 0x00);
    out(PIT_CTR1, 0x48);
    for (int i = 0; i < 100; i++) {
        high += !!(in(PPI_A) & PA_OUT1);
        run_us(100);
    }
    CHECK((high >= 49) && (high <= 51));

    /* Latched in mode 2 after 1 ms: 1843 ticks */
    out(PIT_CTRL, 0x34);
    out(PIT_CTR0, 0x00);
    out(PIT_CTR0, 0x40);
    run_us(1000);
    out(PIT_CTRL, 0x00);
    run_us(1000);
    val = in(PIT_CTR0);
    val |= in(PIT_CTR0) << 8;
    CHECK((0x4000 - val) == 1843);

    /* The gate stops counter 1. */
    out(PPI_B, 0x03);
    run_us(5000);
    CHECK(in(PPI_A) & PA_OUT1);
    stop(dev);
}

int
main(void)
{
    test_reset_and_config();
    test_detection();
    test_loopback();
    test_host();
    test_interrupts();
    test_counters();

    return 0;
}
