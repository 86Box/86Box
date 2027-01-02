/* Differential fuzz test for the event-driven accurate PIT engine.
   Runs the exact same program at the exact same TSC timestamps with every
   half-clock edge as a timer event (pit_test_every_edge = 1) and with the
   event-driven lazy engine (pit_test_every_edge = 0). Every read, every
   non-deferred OUT transition (and its exact 32:32 timer_cb_ts), every XT
   DMA refresh timestamp, every AT refresh ppi.pb toggle observed via
   pit_refresh_sync() / pit_set_refresh_at_enable(), and the final internal
   counter state must be bit-for-bit identical. */
#define PIT_TEST_FORCE_EVERY_EDGE
#include "../../src/pit.c"
#include <86box/mem.h>

#define CHECK(expr)                                                   \
    do {                                                              \
        if (!(expr)) {                                                \
            fprintf(stderr, "%s:%d: FAIL: %s\n", __FILE__, __LINE__,  \
                    #expr);                                           \
            exit(1);                                                  \
        }                                                             \
    } while (0)

cpu_state_t     cpu_state;
vga_window_t    vga_window;
uint64_t        tsc;
int             cpu_use_dynarec, machine, cpu_16bitbus, is286, is386, is486, is8086, isa_cycles = 4;
const machine_t machines[1] = { { .name = "Test" } };

PPI        ppi;
int        ppispeakon;
cpu_events_t    cpu_events;
int             nmi_auto_clear;
pc_cassette_t  *cassette = NULL;

static uint64_t   random_state, hash, events;
static uint32_t   fraction; /* 1 = all timers run in whole CPU cycles */
static pc_timer_t device_timer;

void rivatimer_init(void) { }
void video_record_tsc_changed(UNUSED(uint64_t new_tsc)) { }
void fatal(UNUSED(const char *fmt), ...) { abort(); }
void picint_common(UNUSED(uint16_t num), UNUSED(int level), UNUSED(int set), UNUSED(uint8_t *irq_state)) { }
void speaker_set_out(UNUSED(int out)) { }
void speaker_set_count(UNUSED(uint8_t new_m), UNUSED(int new_count)) { }
void pc_cas_set_out(UNUSED(pc_cassette_t *cas), UNUSED(unsigned char out)) { }

#ifdef _WIN32
/* MinGW COFF emits .refptr stubs for unused functions in pit.c. */
int              cpu_64bitbus, cpu_isa_speed, cpu_agp_speed, cpu_pci_speed;
double           cpu_busspeed;
uint64_t         xt_cpu_multi;
CPU             *cpu_s;
const device_t   i8253_fast_device, i8254_fast_device, i8254_ps2_fast_device;
const pit_intf_t pit_fast_intf;
void            *device_add(UNUSED(const device_t *d)) { return NULL; }
const char      *machine_get_internal_name(void) { return "test"; }
int              machine_xt_ibm5550_init(UNUSED(const machine_t *model)) { return 0; }
int              machine_xt_ibm5550m_init(UNUSED(const machine_t *model)) { return 0; }
int              machine_xt_ibm5535_init(UNUSED(const machine_t *model)) { return 0; }
int              machine_xt_ec1834_init(UNUSED(const machine_t *model)) { return 0; }
void             video_update_timing(void) { }
void             device_speed_changed(void) { }
#endif

void
io_sethandler(UNUSED(uint16_t base), UNUSED(uint16_t size),
              UNUSED(uint8_t (*inb)(uint16_t, void *)), UNUSED(uint16_t (*inw)(uint16_t, void *)),
              UNUSED(uint32_t (*inl)(uint16_t, void *)), UNUSED(void (*outb)(uint16_t, uint8_t, void *)),
              UNUSED(void (*outw)(uint16_t, uint16_t, void *)), UNUSED(void (*outl)(uint16_t, uint32_t, void *)),
              UNUSED(void *priv))
{
}

void
io_handler(UNUSED(uint8_t set), UNUSED(uint16_t base), UNUSED(uint16_t size),
           UNUSED(uint8_t (*inb)(uint16_t, void *)), UNUSED(uint16_t (*inw)(uint16_t, void *)),
           UNUSED(uint32_t (*inl)(uint16_t, void *)), UNUSED(void (*outb)(uint16_t, uint8_t, void *)),
           UNUSED(void (*outw)(uint16_t, uint16_t, void *)), UNUSED(void (*outl)(uint16_t, uint32_t, void *)),
           UNUSED(void *priv))
{
}

static void
note(uint64_t value)
{
    hash = (hash ^ value) * 1099511628211ULL;
}

int
dma_channel_read(int channel)
{
    note(0xD0A00000ULL | (uint32_t) channel);
    note(tsc);
    note((uint64_t) (timer_cb_ts >> 8));
    return 0;
}

static uint32_t
rnd(uint32_t n)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 7;
    random_state ^= random_state << 17;
    return (uint32_t) (random_state >> 16) % n;
}

static void
out_changed(int new_out, int old_out, UNUSED(void *priv))
{
    note(tsc);
    note((uint64_t) (timer_cb_ts >> 8));
    note((uint64_t) (((new_out & 1) << 1) | (old_out & 1)));
}

/* Another device that moves a gate or reads refresh now and then. */
static void
device_timer_over(void *priv)
{
    const uint64_t half = ((pit_t *) priv)->pit_const >> 1ULL;
    const uint64_t min_d = (half >> 32) + 2;

    if (!rnd(4))
        pit_ctr_set_gate(priv, (int) rnd(3), (int) rnd(2));
    if (!rnd(6)) {
        pit_refresh_sync();
        note(0x61000000ULL | (ppi.pb & 0x10));
    }
    note(0xDE000000ULL);
    note(tsc);
    timer_advance_u64(&device_timer, ((min_d + rnd((fraction == 1) ? 60 : 4000)) << 32) | ((fraction == 1) ? 0ULL : rnd(fraction)));
}

static uint8_t
pick_count_byte(int bcd)
{
    if (!rnd(6)) {
        /* Edge values: 0, 1, 2, 3, or non-BCD nibbles when testing BCD. */
        static const uint8_t edge_bin[] = { 0, 1, 2, 3, 4, 0xff };
        static const uint8_t edge_bcd[] = { 0x00, 0x01, 0x02, 0x03, 0x09, 0x0a, 0x0f, 0x99, 0xaf };
        if (bcd)
            return edge_bcd[rnd(sizeof(edge_bcd))];
        return edge_bin[rnd(sizeof(edge_bin))];
    }
    return (uint8_t) rnd(rnd(2) ? 16 : 256);
}

static void
assign_random_out_func(pit_t *pit, int c)
{
    switch (rnd(4)) {
        case 0:
            pit_ctr_set_out_func(pit, c, out_changed);
            break;
        case 1:
            pit_ctr_set_out_func(pit, c, NULL);
            break;
        case 2:
            pit_ctr_set_out_func(pit, c, pit_refresh_timer_at);
            break;
        default:
            pit_ctr_set_out_func(pit, c, pit_refresh_timer_xt);
            break;
    }
}

static void
access_pit(pit_t *pit)
{
    const int c = (int) rnd(3);

    switch (rnd(12)) {
        case 0:
        case 1: {
            const uint8_t mode = (uint8_t) rnd(8);
            const uint8_t bcd  = (uint8_t) rnd(2);
            const uint8_t rw   = (uint8_t) (1 + rnd(3));
            pit_write(0x43, (uint8_t) ((c << 6) | (rw << 4) | (mode << 1) | bcd), pit);
            pit_write((uint16_t) (0x40 + c), pick_count_byte(bcd), pit);
            if (rw == 3)
                pit_write((uint16_t) (0x40 + c), pick_count_byte(bcd), pit);
            break;
        }
        case 2:
            /* Single-byte write (tests incomplete 16-bit write too). */
            pit_write((uint16_t) (0x40 + c), pick_count_byte(pit->counters[c].bcd), pit);
            break;
        case 3:
            pit_write(0x43, rnd(2) ? (uint8_t) (c << 6) : (uint8_t) (0xc0 | rnd(64)), pit);
            break;
        case 4:
            pit_ctr_set_gate(pit, c, (int) rnd(2));
            break;
        case 5:
            pit_ctr_set_using_timer(pit, c, !!rnd(4));
            break;
        case 6:
            if (!rnd(8))
                pit_ctr_set_clock_div(pit, c, 1 + (int) rnd(4));
            else if (!rnd(8))
                pit_set_pit_const(pit, ((uint64_t) (5 + rnd(40)) << 32) | rnd(fraction));
            else if (!rnd(10))
                pit_device_reset(pit);
            else if (!rnd(6))
                assign_random_out_func(pit, c);
            else
                pit_ctr_set_clock_div(pit, c, 1);
            break;
        case 7:
            pit_refresh_sync();
            note(0x61000000ULL | (ppi.pb & 0x10));
            break;
        case 8:
            if (!rnd(4))
                pit_set_refresh_at_enable((int) rnd(2));
            pit_refresh_sync();
            note(0x61000000ULL | (ppi.pb & 0x10));
            break;
        case 9:
            note((uint64_t) pit_ctr_get_outlevel(pit, c));
            break;
        default:
            note(pit_read((uint16_t) (0x40 + c), pit));
            break;
    }
}

typedef struct pit_snapshot_t {
    uint64_t hash;
    int      dev_clock;
    uint8_t  ppi_pb;
    ctr_t    ctr[NUM_COUNTERS];
} pit_snapshot_t;

static void
snapshot_pit(pit_t *pit, pit_snapshot_t *snap)
{
    pit_catch_up_all(pit);
    snap->hash      = hash;
    snap->dev_clock = pit->clock;
    snap->ppi_pb    = ppi.pb;
    for (int i = 0; i < NUM_COUNTERS; i++)
        snap->ctr[i] = pit->counters[i];
}

static void
check_snapshots_equal(int seed, const pit_snapshot_t *exp, const pit_snapshot_t *got)
{
    if (exp->hash != got->hash || exp->dev_clock != got->dev_clock || exp->ppi_pb != got->ppi_pb) {
        fprintf(stderr, "seed %d mismatch: hash %llx vs %llx, dev_clock %d vs %d, ppi.pb %02x vs %02x\n",
                seed, (unsigned long long) exp->hash, (unsigned long long) got->hash,
                exp->dev_clock, got->dev_clock, exp->ppi_pb, got->ppi_pb);
        exit(1);
    }
    for (int i = 0; i < NUM_COUNTERS; i++) {
        const ctr_t *a = &exp->ctr[i];
        const ctr_t *b = &got->ctr[i];
        if (a->count != b->count || a->state != b->state || a->out != b->out ||
            a->null_count != b->null_count || a->newcount != b->newcount ||
            a->incomplete != b->incomplete || a->latch != b->latch ||
            a->s1_det != b->s1_det || a->clock != b->clock || a->clock_phase != b->clock_phase) {
            fprintf(stderr,
                    "seed %d ctr %d mismatch (m=%d bcd=%d gate=%d using=%d div=%d l=%u):\n"
                    "  exp: count=%d(0x%x) state=%d out=%d null=%d new=%d inc=%d latch=%d s1=%d clk=%d ph=%d\n"
                    "  got: count=%d(0x%x) state=%d out=%d null=%d new=%d inc=%d latch=%d s1=%d clk=%d ph=%d\n",
                    seed, i, a->m, a->bcd, a->gate, a->using_timer, a->clock_div, a->l,
                    a->count, (unsigned) a->count, a->state, a->out, a->null_count, a->newcount,
                    a->incomplete, a->latch, a->s1_det, a->clock, a->clock_phase,
                    b->count, (unsigned) b->count, b->state, b->out, b->null_count, b->newcount,
                    b->incomplete, b->latch, b->s1_det, b->clock, b->clock_phase);
            exit(1);
        }
    }
}

static pit_snapshot_t
run_fuzz(int seed, int every_edge)
{
    pit_t          *pit;
    pit_snapshot_t  snap;
    uint64_t        last = 0;

    pit_test_every_edge = every_edge;
    random_state        = ((uint64_t) seed + 1) * 0x9e3779b97f4a7c15ULL;
    hash                = 14695981039346656037ULL;
    is486               = (seed & 8) ? 1 : 0;
    cpu_use_dynarec     = 0;
    fraction            = (seed & 1) ? 1 : (1U << 30);
    is386               = !!(seed & 2);
    cycles              = 0;
    tsc                 = 0;
    ppi.pb              = 0;
    refresh_at_enable   = 1;
    PITCONST            = ((uint64_t) (6 + 2 * rnd(12)) << 32) | rnd(fraction);

    timer_init();
    pit             = pit_init(&i8254_device);
    pit_devs[0]     = pit_classic_intf;
    pit_devs[0].data = pit;

    for (int c = 0; c < NUM_COUNTERS; c++) {
        pit_ctr_set_gate(pit, c, 1);
        if (seed >= 180)
            assign_random_out_func(pit, c);
        else
            pit_ctr_set_out_func(pit, c, out_changed);
    }

    timer_add(&device_timer, device_timer_over, pit, 0);
    timer_set_delay_u64(&device_timer, (1000ULL << 32) | ((fraction == 1) ? (1ULL << 16) : 0ULL));

    /* Fixed TSC steps so both engines see identical operations at identical TSCs. */
    const int steps = (seed >= 200) ? 2000 : 12000;
    for (int s = 0; s < steps; s++) {
        if (!rnd((seed & 4) ? 3 : 30))
            access_pit(pit);

        /* Occasional WRMSR TSC jump forward or backward. */
        if ((seed & 16) && !rnd(1500)) {
            const int64_t jump = ((int64_t) rnd(100000) - 50000);
            timer_set_new_tsc((uint64_t) ((int64_t) tsc + jump));
            last = 0;
        }

        const uint64_t dt = 1 + rnd((seed >= 200) ? 5000 : 40);
        tsc += dt;
        cycles -= (int32_t) dt;
        if (TIMER_VAL_LESS_THAN_VAL(timer_target, tsc)) {
            events += (timer_target != last);
            last = timer_target;
            timer_process();
        }
    }

    snapshot_pit(pit, &snap);
    pit_close(pit);
    timer_close();
    return snap;
}

static void
test_at_steady_state(void)
{
    pit_t   *pit;
    uint64_t exp_hash, got_hash;
    uint64_t exp_events, got_events;
    uint8_t  exp_pb, got_pb;

    for (int mode = 0; mode < 2; mode++) {
        pit_test_every_edge = (mode == 0) ? 1 : 0;
        hash                = 14695981039346656037ULL;
        is486               = 1;
        is386               = 1;
        cpu_use_dynarec     = 0;
        cycles              = 0;
        tsc                 = 0;
        ppi.pb              = 0;
        refresh_at_enable   = 1;
        events              = 0;
        /* ~33 MHz 486 */
        PITCONST = (uint64_t) ((33000000.0 / 1193182.0) * 4294967296.0);

        timer_init();
        pc_timer_t sentinel;
        timer_add(&sentinel, NULL, NULL, 0);
        timer_set_delay_u64(&sentinel, 0x3fffffffULL << 32);
        pit              = pit_init(&i8254_device);
        pit_devs[0]      = pit_classic_intf;
        pit_devs[0].data = pit;
        for (int c = 0; c < NUM_COUNTERS; c++)
            pit_ctr_set_gate(pit, c, 1);
        pit_ctr_set_out_func(pit, 0, out_changed);
        pit_ctr_set_out_func(pit, 1, pit_refresh_timer_at);
        pit_ctr_set_out_func(pit, 2, out_changed);
        pit_ctr_set_gate(pit, 2, 0);

        /* Ch0: Mode 3, 0x0000 (18.2 Hz) */
        pit_write(0x43, 0x36, pit);
        pit_write(0x40, 0x00, pit);
        pit_write(0x40, 0x00, pit);
        /* Ch1: Mode 2, 0x0012 (66.288 kHz AT DRAM refresh) */
        pit_write(0x43, 0x54, pit);
        pit_write(0x41, 0x12, pit);
        /* Ch2: Mode 3, muted speaker */
        pit_write(0x43, 0xb6, pit);
        pit_write(0x42, 0x98, pit);
        pit_write(0x42, 0x04, pit);

        /* Simulate 1 full second (33,000,000 CPU cycles). */
        uint64_t end_tsc = tsc + 33000000ULL;
        while (tsc < end_tsc) {
            uint64_t next = timer_target;
            if (TIMER_VAL_LESS_THAN_VAL(end_tsc, next))
                next = end_tsc;
            if (next <= tsc)
                next = tsc;
            tsc = next;
            if (TIMER_VAL_LESS_THAN_VAL(timer_target, tsc)) {
                events++;
                timer_process();
            }
            if (tsc == end_tsc)
                break;
        }

        pit_refresh_sync();
        if (mode == 0) {
            exp_hash   = hash;
            exp_events = events;
            exp_pb     = ppi.pb;
        } else {
            got_hash   = hash;
            got_events = events;
            got_pb     = ppi.pb;
        }

        pit_close(pit);
        timer_close();
    }

    CHECK(got_hash == exp_hash);
    CHECK(got_pb == exp_pb);
    CHECK(got_events < 50);
    printf("AT steady-state 1s (33 MHz 486): every_edge=%llu events, optimized=%llu events (%.1fx reduction)\n",
           (unsigned long long) exp_events, (unsigned long long) got_events,
           (double) exp_events / (double) (got_events ? got_events : 1));
}

int
main(void)
{
    uint64_t every = 0;
    uint64_t opt   = 0;

    for (int seed = 0; seed < 240; seed++) {
        pit_snapshot_t exp_snap, got_snap;

        events   = 0;
        exp_snap = run_fuzz(seed, 1);
        every += events;

        events   = 0;
        got_snap = run_fuzz(seed, 0);
        opt += events;

        check_snapshots_equal(seed, &exp_snap, &got_snap);
    }

    CHECK(opt < every / 2);
    printf("Fuzz (240 seeds): every_edge=%llu events, optimized=%llu events (%.2fx reduction)\n",
           (unsigned long long) every, (unsigned long long) opt,
           (double) every / (double) (opt ? opt : 1));

    test_at_steady_state();
    return 0;
}
