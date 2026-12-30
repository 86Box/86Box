/* The port handler lists of io.c: a handler is on a port once, however
   often it is set, and removing it leaves nothing behind. */
#include "../../src/io.c"

/* ---- stand-ins -------------------------------------------------------- */

cpu_state_t     cpu_state;
const machine_t machines[] = { [1] = { .bus_flags = MACHINE_PC98 } };
int             machine;
uint32_t        cr4;
uint32_t        dr[8];
int             trap;
int             cpu_dr_io_armed;
uint16_t        io_port;
uint32_t        io_val;
uint8_t         io_size;
uint8_t         io_write;
uint8_t         io_cycle;
uint8_t         io_cycle_smi;
uint32_t        amstrad_latch;
int             cpu_pc98_hooks;
int             io_delay;
int             io_delay_multi;
int             pci_flags;
uint32_t        pci_base;
uint32_t        pci_size;
vga_window_t    vga_window;

void
fatal(const char *fmt, ...)
{
    puts(fmt);
    exit(1);
}

uint8_t  pci_read(uint16_t port, void *priv) { (void) port; (void) priv; return 0xff; }
uint16_t pci_readw(uint16_t port, void *priv) { (void) port; (void) priv; return 0xffff; }
uint32_t pci_readl(uint16_t port, void *priv) { (void) port; (void) priv; return 0xffffffff; }
void     pci_write(uint16_t port, uint8_t val, void *priv) { (void) port; (void) val; (void) priv; }
void     pci_writew(uint16_t port, uint16_t val, void *priv) { (void) port; (void) val; (void) priv; }
void     pci_writel(uint16_t port, uint32_t val, void *priv) { (void) port; (void) val; (void) priv; }
int  cpu_pc98_vx_bus_active_impl(void) { return 0; }
void fdc37mx0x_watchdog_reset_ext(int origin) { (void) origin; }
int  machine_xt_ibm5550_init(const machine_t *m) { (void) m; return 0; }
int  machine_xt_ibm5550m_init(const machine_t *m) { (void) m; return 0; }
int  machine_xt_ibm5535_init(const machine_t *m) { (void) m; return 0; }

/* ---- the handlers ----------------------------------------------------- */

static int failures;
static int checks;

#define CHECK(cond, ...)                                \
    do {                                                \
        checks++;                                       \
        if (!(cond)) {                                  \
            failures++;                                 \
            printf("FAIL %s:%d: ", __func__, __LINE__); \
            printf(__VA_ARGS__);                        \
            printf("\n");                               \
        }                                               \
    } while (0)

static int calls[2];
static int waits;

void
cpu_pc98_io_wait_impl(uint16_t port, unsigned size)
{
    CHECK(port == 0x62 && size == 1, "unexpected wait on port %04X, size %u", port, size);
    waits++;
}

static uint8_t
rd_waits(uint16_t port, void *priv)
{
    (void) port;
    (void) priv;
    return waits;
}

static uint8_t
rd(uint16_t port, void *priv)
{
    (void) port;
    calls[*(int *) priv]++;
    return 0x5a;
}

static void
wr(uint16_t port, uint8_t val, void *priv)
{
    (void) port;
    (void) val;
    calls[*(int *) priv]++;
}

static void
wr_other(uint16_t port, uint8_t val, void *priv)
{
    wr(port, val, priv);
}

static void
wr_remap(uint16_t port, uint8_t val, void *priv)
{
    wr(port, val, priv);
    io_removehandler(0x3de, 2, rd, NULL, NULL, wr_remap, NULL, NULL, priv);
    io_sethandler(0x3de, 2, rd, NULL, NULL, wr_remap, NULL, NULL, priv);
}

static int
on_port(uint16_t port)
{
    int n    = 0;
    int back = 0;

    for (const io_t *p = io[port]; p; p = p->next) {
        n++;
        CHECK((p->next != NULL) || (io_last[port] == p), "port %04X: the list's end", port);
    }
    for (const io_t *p = io_last[port]; p; p = p->prev)
        back++;
    CHECK(n == back, "port %04X: %d handlers forwards, %d backwards", port, n, back);
    return n;
}

int
main(void)
{
    static int a = 0;
    static int b = 1;

    io_init();

    /* Twice the same, then removed once. */
    io_sethandler(0x3de, 2, rd, NULL, NULL, wr, NULL, NULL, &a);
    io_sethandler(0x3de, 2, rd, NULL, NULL, wr, NULL, NULL, &a);
    CHECK((on_port(0x3de) == 1) && (on_port(0x3df) == 1), "set twice: %d and %d handlers", on_port(0x3de), on_port(0x3df));
    outb(0x3de, 0);
    CHECK(calls[0] == 1, "one write reaches it %d times", calls[0]);
    CHECK((inb(0x3df) == 0x5a) && (calls[0] == 2), "one read reaches it %d times", calls[0] - 1);
    io_removehandler(0x3de, 2, rd, NULL, NULL, wr, NULL, NULL, &a);
    CHECK(!on_port(0x3de) && !on_port(0x3df) && !io_last[0x3de], "removed once: %d handlers left", on_port(0x3de));

    /* An overlap: the ports already there stay as they are, the others are added. */
    io_sethandler(0x100, 4, rd, NULL, NULL, wr, NULL, NULL, &a);
    io_sethandler(0x102, 4, rd, NULL, NULL, wr, NULL, NULL, &a);
    for (int i = 0; i < 6; i++)
        CHECK(on_port(0x100 + i) == 1, "overlap: %d handlers on %04X", on_port(0x100 + i), 0x100 + i);
    io_removehandler(0x100, 6, rd, NULL, NULL, wr, NULL, NULL, &a);
    for (int i = 0; i < 6; i++)
        CHECK(!on_port(0x100 + i), "overlap: %d handlers left on %04X", on_port(0x100 + i), 0x100 + i);

    /* Another device, or another function, is another handler; the order is that of the first set. */
    io_sethandler(0x200, 1, rd, NULL, NULL, wr, NULL, NULL, &a);
    io_sethandler(0x200, 1, rd, NULL, NULL, wr, NULL, NULL, &b);
    io_sethandler(0x200, 1, rd, NULL, NULL, wr_other, NULL, NULL, &a);
    io_sethandler(0x200, 1, rd, NULL, NULL, wr, NULL, NULL, &a);
    CHECK(on_port(0x200) == 3, "three handlers: %d", on_port(0x200));
    CHECK((io[0x200]->priv == &a) && (io[0x200]->next->priv == &b) && (io_last[0x200]->outb == wr_other), "in their order");
    io_removehandler(0x200, 1, rd, NULL, NULL, wr, NULL, NULL, &a);
    CHECK((on_port(0x200) == 2) && (io[0x200]->priv == &b), "the others stay");
    io_removehandler(0x200, 1, rd, NULL, NULL, wr, NULL, NULL, &a);
    CHECK(on_port(0x200) == 2, "a handler not there: nothing removed");

    /* A write that makes the card set its ports again, as a mapping register
       does: set twice, the entry the write was about to go on with was the one
       freed. */
    io_init();
    io_sethandler(0x3de, 2, rd, NULL, NULL, wr_remap, NULL, NULL, &a);
    io_sethandler(0x3de, 2, rd, NULL, NULL, wr_remap, NULL, NULL, &a);
    calls[0] = 0;
    for (int i = 0; i < 10; i++)
        outb(0x3df, i);
    CHECK((calls[0] == 10) && (on_port(0x3df) == 1), "remapped in its own write: %d calls for 10 writes, %d handlers", calls[0], on_port(0x3df));

    /* Every other port. */
    io_sethandler_interleaved(0x300, 4, rd, NULL, NULL, wr, NULL, NULL, &a);
    io_sethandler(0x300, 4, rd, NULL, NULL, wr, NULL, NULL, &a);
    for (int i = 0; i < 4; i++)
        CHECK(on_port(0x300 + i) == 1, "interleaved: %d handlers on %04X", on_port(0x300 + i), 0x300 + i);

    io_init();
    CHECK(!on_port(0x3df) && !on_port(0x300), "none after io_init()");

    /* The text GDC has one byte handler. Each CURD read needs its wait
       before the handler runs, including reads after the first one. */
    machine        = 1;
    cpu_pc98_hooks = 1;
    io_sethandler(0x62, 1, rd_waits, NULL, NULL, NULL, NULL, NULL, NULL);
    for (int i = 1; i <= 5; i++) {
        int seen = inb(0x62);
        CHECK(seen == i, "CURD read %d: expected %d waits, got %d", i, i, seen);
    }
    io_init();

    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
