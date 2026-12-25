/* EC 1834 system board PPI, keyboard interface and NMI logic. The PPI is the
   real one; timers, interrupts and the I/O bus are replaced here. */
#include "../../src/device/kbc_ec1834.c"

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(1); \
    } \
} while (0)

#define MAX_IO 16

typedef struct io_entry_t {
    uint16_t base;
    uint16_t size;
    uint8_t (*rb)(uint16_t, void *);
    uint16_t (*rw)(uint16_t, void *);
    void (*wb)(uint16_t, uint8_t, void *);
    void (*ww)(uint16_t, uint16_t, void *);
    void *priv;
} io_entry_t;

static io_entry_t  io_entries[MAX_IO];
static int         io_count;
static pc_timer_t *timers[8];
static int         timer_count;
static int         nmi_count;
static uint16_t    irqs;
static int         gate2;
static int         speaker_gate;
static int         speaker_data;
static int         primary_mda;
static int         imr_timing;

uint64_t        TIMER_USEC = 1ULL << 32; /* one tick per microsecond */
uint64_t        tsc;
int             nmi_mask;
CPU_DEFINE_TEST_STUB();
uint32_t        mem_size = 640;
int             gfxcard[GFXCARD_MAX] = { VID_INTERNAL };
fdd_drive_t     drives[FDD_NUM];
static int      fdd_present[FDD_NUM];
pit_intf_t      pit_devs[2];
int             keyboard_scan;
void            (*keyboard_send)(uint16_t val);
const scancode  scancode_set1[512];

void timer_enable(pc_timer_t *timer) { timer->flags |= TIMER_ENABLED; }
void timer_disable(pc_timer_t *timer) { timer->flags &= ~TIMER_ENABLED; }
void timer_process(void) { }

void
timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start)
{
    CHECK(timer_count < 8);
    memset(timer, 0, sizeof(*timer));
    timer->callback       = callback;
    timer->priv           = priv;
    timers[timer_count++] = timer;
    if (start) {
        timer->ts_integer = tsc;
        timer_enable(timer);
    }
}

void pic_set_force_xt_imr_timing(int enable) { imr_timing = enable; }
void nmi_raise(void) { nmi_count++; }

void
picint_common(uint16_t num, int level, int set, UNUSED(uint8_t *irq_state))
{
    CHECK(!level);
    if (set)
        irqs |= num;
    else
        irqs &= ~num;
}

void speaker_set_input(int gate, int data) { speaker_gate = !!gate; speaker_data = !!data; }

static void
set_gate(UNUSED(void *data), int counter, int gate)
{
    CHECK(counter == 2);
    gate2 = !!gate;
}

int fdd_get_flags(void *priv) { return fdd_present[(fdd_drive_t *) priv - drives]; }
int video_is_cga(void) { return !primary_mda; }
int video_is_mda(void) { return primary_mda; }
void keyboard_set_table(const scancode *ptr) { CHECK(ptr == scancode_set1); }
void keyboard_set_soft_layout(UNUSED(int layout)) { }
void keyboard_set_repeat(uint32_t delay_us, UNUSED(uint32_t period_us)) { CHECK(delay_us == 500000); }

void *device_add(const device_t *dev) { return dev->init(dev); }

void
io_sethandler(uint16_t base, uint16_t size,
              uint8_t (*rb)(uint16_t, void *), uint16_t (*rw)(uint16_t, void *),
              UNUSED(uint32_t (*rl)(uint16_t, void *)), void (*wb)(uint16_t, uint8_t, void *),
              void (*ww)(uint16_t, uint16_t, void *), UNUSED(void (*wl)(uint16_t, uint32_t, void *)),
              void *priv)
{
    CHECK(io_count < MAX_IO);
    io_entries[io_count++] = (io_entry_t) { base, size, rb, rw, wb, ww, priv };
}

static io_entry_t *
io_find(uint16_t port, int write)
{
    for (int i = 0; i < io_count; i++) {
        io_entry_t *e = &io_entries[i];

        if ((port >= e->base) && (port < (e->base + e->size)) && (write ? (e->wb != NULL) : (e->rb != NULL)))
            return e;
    }

    return NULL;
}

static uint8_t
in(uint16_t port)
{
    io_entry_t *e = io_find(port, 0);

    return e ? e->rb(port, e->priv) : 0xff;
}

static void
out(uint16_t port, uint8_t val)
{
    io_entry_t *e = io_find(port, 1);

    if (e)
        e->wb(port, val, e->priv);
}

static void
run_us(uint64_t us)
{
    while (us--) {
        tsc++;
        for (int i = 0; i < timer_count; i++) {
            if ((timers[i]->flags & TIMER_ENABLED) && (timers[i]->ts_integer <= tsc)) {
                timer_disable(timers[i]);
                timers[i]->callback(timers[i]->priv);
            }
        }
    }
}

static void *
start(void)
{
    io_count = timer_count = nmi_count = 0;
    irqs     = 0;
    memset(pit_devs, 0, sizeof(pit_devs));
    pit_devs[0].set_gate = set_gate;

    void *dev = kbc_ec1834_device.init(&kbc_ec1834_device);

    CHECK(imr_timing);

    return dev;
}

static void
stop(void *dev)
{
    void *chip = ((kbc_ec1834_t *) dev)->ppi;

    kbc_ec1834_device.close(dev);
    CHECK((keyboard_send == NULL) && !imr_timing);
    i8255_device.close(chip);
}

/* The keyboard reset of the BIOS (F000:F9C7) up to the wait for IRQ 1. */
static void
bios_kbd_reset(uint64_t low_us)
{
    out(0x61, 0x08);
    run_us(low_us);
    out(0x61, 0xc8);
    out(0x61, 0x48);
}

static void
test_switches(void)
{
    void *dev = start();

    out(0x63, 0x99);
    out(0x61, 0xc8);

    memset(fdd_present, 0, sizeof(fdd_present));
    hasfpu   = 0;
    mem_size = 256;
    CHECK(in(0x60) == 0x20);
    mem_size = 640;
    CHECK(in(0x60) == 0x28);
    hasfpu = 1;
    CHECK(in(0x60) == 0x2a);
    fdd_present[0] = 1;
    CHECK(in(0x60) == 0x2b);
    fdd_present[1] = 1;
    CHECK(in(0x60) == 0x6b);
    fdd_present[2] = 1;
    CHECK(in(0x60) == 0xab);
    fdd_present[3] = 1;
    CHECK(in(0x60) == 0xeb);
    fdd_present[4] = 1;
    CHECK(in(0x60) == 0xeb);

    /* With PB7 = 0 port A shows the scan code, 0 when there is none. */
    out(0x61, 0x08);
    CHECK(in(0x60) == 0x00);
    stop(dev);

    /* Another card in place of COL. */
    gfxcard[0]  = VID_INTERNAL + 1;
    primary_mda = 1;
    dev         = start();
    out(0x63, 0x99);
    out(0x61, 0xc8);
    CHECK((in(0x60) & 0x30) == 0x30);
    in(0x3d4);
    CHECK(!(in(0x62) & 0x40));
    gfxcard[0]  = VID_INTERNAL;
    primary_mda = 0;
    stop(dev);
}

static void
test_ports_b_and_c(void)
{
    void *dev = start();

    /* The POST writes its progress to port A in this mode. */
    out(0x63, 0x89);
    out(0x60, 0x03);
    CHECK(in(0x60) == 0x03);

    out(0x63, 0x99);
    CHECK(in(0x61) == 0x00);
    out(0x61, 0x4b);
    CHECK(in(0x61) == 0x4b);
    CHECK(gate2 && speaker_gate && speaker_data);
    out(0x61, 0x48);
    CHECK(!gate2 && !speaker_gate && !speaker_data);

    ppispeakon = 1;
    CHECK(in(0x62) == 0x20);
    ppispeakon = 0;
    CHECK(in(0x62) == 0x00);
    stop(dev);
}

static void
test_nmi(void)
{
    void       *dev = start();
    io_entry_t *e;

    out(0x63, 0x99);
    out(0x61, 0x48);
    CHECK((in(0x81) & 0x18) == 0x18);

    /* Masked after reset, but latched; the mask lets it through later. */
    out(0x3d4, 0x0e);
    CHECK((nmi_count == 0) && (in(0x62) & 0x40));
    CHECK((in(0x80) == 0xd4) && (in(0x81) == (0x03 | 0x04 | 0x08)));
    out(0xa0, 0x80);
    CHECK(nmi_count == 1);

    /* Bit 5 clears the latch, and its release raises nothing. */
    out(0x61, 0x68);
    CHECK(!(in(0x62) & 0x40));
    out(0x61, 0x48);
    CHECK(!(in(0x62) & 0x40) && (nmi_count == 1));
    CHECK(in(0x80) == 0xd4);

    /* Byte read at an odd address: /IOR and /BHE low. */
    CHECK(in(0x3d5) == 0xff);
    CHECK((nmi_count == 2) && (in(0x80) == 0xd5) && (in(0x81) == (0x03 | 0x10)));

    /* One NMI until the latch is cleared. */
    out(0x3d5, 0x00);
    CHECK((nmi_count == 2) && (in(0x81) == (0x03 | 0x08)));

    /* While bit 5 is 1 nothing is latched. */
    out(0x61, 0x68);
    out(0x3d4, 0x00);
    out(0x61, 0x48);
    CHECK(!(in(0x62) & 0x40) && (nmi_count == 2));

    /* A word is one cycle with /BHE low. */
    e = io_find(0x3d4, 1);
    e->ww(0x3d4, 0x1234, e->priv);
    CHECK((nmi_count == 3) && (in(0x80) == 0xd4) && (in(0x81) == (0x03 | 0x08)));
    out(0x61, 0x68);
    out(0x61, 0x48);
    CHECK(e->rw(0x3d6, e->priv) == 0xffff);
    CHECK((nmi_count == 4) && (in(0x80) == 0xd6) && (in(0x81) == (0x03 | 0x10)));
    out(0x61, 0x68);
    out(0x61, 0x48);

    /* Cleared while masked: gone. */
    out(0xa0, 0x00);
    out(0x3d7, 0x00);
    out(0x61, 0x68);
    out(0x61, 0x48);
    out(0xa0, 0x80);
    CHECK(nmi_count == 4);

    /* The rest of the COL ports and the absent adapters do not trap. */
    out(0x3d3, 0x00);
    out(0x3d8, 0x00);
    out(0x3b4, 0x00);
    out(0x3f8, 0x00);
    out(0x2f8, 0x00);
    out(0x380, 0x00);
    out(0x3a0, 0x00);
    CHECK(!(in(0x62) & 0x40) && (nmi_count == 4));

    /* RESET masks the NMI again. */
    kbc_ec1834_device.reset(dev);
    CHECK(!nmi_mask);
    stop(dev);
}

static void
test_keyboard(void)
{
    void      *dev = start();
    pc_timer_t saved[8];

    CHECK(keyboard_scan == 1);
    out(0x63, 0x99);
    bios_kbd_reset(36000);
    CHECK(!irqs);
    run_us(2000);
    CHECK((irqs == 0x02) && (in(0x60) == 0xaa));

    /* No second code until PB7 clears the first; afterwards port A is 0.
       The host's thread, which sends the keys, must leave the timers alone. */
    for (int i = 0; i < timer_count; i++)
        saved[i] = *timers[i];
    keyboard_send(0x1e);
    keyboard_send(0x9e);
    for (int i = 0; i < timer_count; i++)
        CHECK(!memcmp(&saved[i], timers[i], sizeof(pc_timer_t)));
    run_us(20000);
    CHECK(in(0x60) == 0xaa);
    out(0x61, 0xc8);
    CHECK(!irqs);
    run_us(5000);
    CHECK(!irqs);
    out(0x61, 0x48);
    CHECK(in(0x60) == 0x00);
    run_us(2000);
    CHECK((irqs == 0x02) && (in(0x60) == 0x1e));
    out(0x61, 0xc8);
    out(0x61, 0x48);
    run_us(2000);
    CHECK((irqs == 0x02) && (in(0x60) == 0x9e));
    out(0x61, 0xc8);
    out(0x61, 0x48);
    run_us(20000);
    CHECK(!irqs && (in(0x60) == 0x00));

    /* A short KBCLK low only holds the codes back. */
    keyboard_send(0x01);
    out(0x61, 0x08);
    run_us(5000);
    CHECK(!irqs);
    out(0x61, 0x48);
    run_us(2000);
    CHECK((irqs == 0x02) && (in(0x60) == 0x01));

    /* A reset drops the waiting codes. */
    keyboard_send(0x81);
    bios_kbd_reset(14000); /* as in DR0KBR.DGS */
    run_us(2000);
    CHECK(in(0x60) == 0xaa);
    out(0x61, 0xc8);
    out(0x61, 0x48);
    run_us(5000);
    CHECK(!irqs);

    /* The codes for a fake shift are not sent. */
    keyboard_send(0x100);
    run_us(5000);
    CHECK(!irqs);
    stop(dev);
}

static void
test_fifo(void)
{
    void         *dev = start();
    kbc_ec1834_t *kbc = (kbc_ec1834_t *) dev;

    out(0x63, 0x99);
    bios_kbd_reset(36000);
    run_us(2000);

    /* IRQ 1 stays up: a held key leaves room for its break code. */
    for (int i = 0; i < 20; i++) {
        keyboard_send(0xe0);
        keyboard_send(0x48);
        run_us(1000);
    }
    CHECK(kbc->fifo_count == 8);
    keyboard_send(0xe0);
    keyboard_send(0xc8);
    run_us(1000);
    CHECK(kbc->fifo_count == 10);

    for (int i = 0; i < 20; i++)
        keyboard_send(0x02 + i);
    run_us(1000);
    CHECK(kbc->fifo_count == KBD_FIFO_SIZE);

    for (int i = 0; i < 8; i++) {
        out(0x61, 0xc8);
        out(0x61, 0x48);
        run_us(2000);
        CHECK(in(0x60) == ((i & 1) ? 0x48 : 0xe0));
    }
    stop(dev);
}

int
main(void)
{
    test_switches();
    test_ports_b_and_c();
    test_nmi();
    test_keyboard();
    test_fifo();

    return 0;
}
