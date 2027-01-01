/* Port 61h of Compaq's 386 boards: the fail-safe timer's latch (bit 7), its
   NMI, and bit 2, which clears the latch and holds it clear. */
#include "../../src/port_6x.c"

typedef uint8_t (*inb_t)(uint16_t, void *);
typedef void (*outb_t)(uint16_t, uint8_t, void *);

static inb_t  port_in;
static outb_t port_out;
static void  *port_priv;
static void (*fail_safe_out)(int new_out, int old_out, void *priv);
static int    fail_safe_gate;

/* What port_6x.c needs from the rest of the emulator. */
PPI             ppi;
pit_intf_t      pit_devs[2];
int             ppispeakon;
int             machine;
int             hasfpu;
int             nmi_mask;
int             is486;
int             isa_cycles;
cpu_events_t    cpu_events;
cpu_state_t     cpu_state;
fdd_drive_t     drives[FDD_NUM];
uint64_t        TIMER_USEC;
const machine_t machines[1];
const device_t  i8254_sec_fast_device;

static void set_gate(void *data, int id, int gate) { if ((data == &fail_safe_gate) && (id == 0)) fail_safe_gate = gate; }
static void set_out_func(void *data, int id, void (*func)(int, int, void *)) { if ((data == &fail_safe_gate) && (id == 0)) fail_safe_out = func; }
const pit_intf_t pit_fast_intf = { .set_gate = set_gate, .set_out_func = set_out_func };

void *device_add(const device_t *d) { return (d == &i8254_sec_fast_device) ? &fail_safe_gate : NULL; }
void  speaker_set_input(int gate, int data) { (void) gate; (void) data; }
void  timer_enable(pc_timer_t *t) { (void) t; }
void  timer_disable(pc_timer_t *t) { (void) t; }
void  timer_add(pc_timer_t *t, void (*cb)(void *), void *priv, int start) { (void) t; (void) cb; (void) priv; (void) start; }
void  picint_common(uint16_t num, int level, int set, uint8_t *state) { (void) num; (void) level; (void) set; (void) state; }
void  pit_refresh_sync(void) { }
int   fdd_get_flags(void *drive) { (void) drive; return 0; }
int   video_is_mda(void) { return 0; }
int   video_is_cga(void) { return 0; }
uint8_t xi8088_turbo_get(void) { return 0; }
void  xi8088_turbo_set(uint8_t val) { (void) val; }

void
io_sethandler(uint16_t base, uint16_t size, inb_t inb, uint16_t (*inw)(uint16_t, void *), uint32_t (*inl)(uint16_t, void *),
              outb_t outb, void (*outw)(uint16_t, uint16_t, void *), void (*outl)(uint16_t, uint32_t, void *), void *priv)
{
    (void) size; (void) inw; (void) inl; (void) outw; (void) outl;
    if (base == 0x61) {
        port_in   = inb;
        port_out  = outb;
        port_priv = priv;
    }
}

static int failed;

#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); failed = 1; } } while (0)

static uint8_t in(void) { return port_in(0x61, port_priv) & 0x8f; }
static void    out(uint8_t val) { port_out(0x61, val, port_priv); }
static void    timer_runs_out(void) { fail_safe_out(0, 1, NULL); fail_safe_out(1, 0, NULL); }

int
main(void)
{
    pit_devs[0] = pit_fast_intf;
    port_6x_init(&port_6x_compaq_device);
    CHECK(fail_safe_gate == 1); /* "always on" */

    /* Bit 2 set: neither a latch nor an NMI. */
    out(0x0c);
    timer_runs_out();
    CHECK(in() == 0x0c);
    CHECK(!nmi);

    /* Bit 2 clear, NMI masked in port 70h: the latch reads as bit 7, stays
       over other writes, and a pulse of bit 2 clears it and its NMI. */
    out(0x08);
    fail_safe_out(0, 1, NULL);
    CHECK(in() == 0x08);
    fail_safe_out(1, 0, NULL);
    CHECK(in() == 0x88);
    out(0x09);
    CHECK(in() == 0x89);
    out(0x0c);
    CHECK(in() == 0x0c);
    CHECK(!nmi);
    out(0x08);
    CHECK(in() == 0x08);

    /* NMI open: the processor gets it. */
    nmi_mask = 0x80;
    timer_runs_out();
    CHECK(nmi);

    /* Other boards have neither the timer nor bit 7. */
    fail_safe_gate = 0;
    port_6x_init(&port_6x_device);
    CHECK(fail_safe_gate == 0);
    ppi.pb = 0xff;
    CHECK(in() == 0x0f);

    return failed;
}
