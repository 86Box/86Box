/* The PIT may leave out the timer event of a rising edge no counter looks at.
   The guest must not notice: the same random program runs with every edge an
   event (as on a 486) and without, and what it reads, when the
   outputs change and where the interpreter's slices end must be equal. */
#include "../../src/pit.c"
#include <86box/mem.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(1); \
    } \
} while (0)

cpu_state_t   cpu_state;
vga_window_t  vga_window;
uint64_t      tsc;
int           cpu_use_dynarec, machine, cpu_16bitbus, is286, is386, is486, is8086, isa_cycles = 4;
const machine_t machines[1] = { { .name = "Test" } };

static uint64_t   random_state, hash, events;
static uint32_t   fraction; /* 1 = all timers run in whole CPU cycles */
static pc_timer_t device_timer;

void rivatimer_init(void) { }
void fatal(UNUSED(const char *fmt), ...) { abort(); }
void picint_common(UNUSED(uint16_t num), UNUSED(int level), UNUSED(int set), UNUSED(uint8_t *irq_state)) { }

void
io_sethandler(UNUSED(uint16_t base), UNUSED(uint16_t size),
              UNUSED(uint8_t (*inb)(uint16_t, void *)), UNUSED(uint16_t (*inw)(uint16_t, void *)),
              UNUSED(uint32_t (*inl)(uint16_t, void *)), UNUSED(void (*outb)(uint16_t, uint8_t, void *)),
              UNUSED(void (*outw)(uint16_t, uint16_t, void *)), UNUSED(void (*outl)(uint16_t, uint32_t, void *)),
              UNUSED(void *priv))
{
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
note(uint64_t value)
{
    hash = (hash ^ value) * 1099511628211ULL;
}

static void
out_changed(int new_out, int old_out, UNUSED(void *priv))
{
    note(tsc);
    note((uint64_t) (timer_cb_ts >> 8));
    note((new_out << 1) | old_out);
}

/* Another device, which moves a gate now and then. */
static void
device_timer_over(void *priv)
{
    if (!rnd(4))
        pit_ctr_set_gate(priv, rnd(3), rnd(2));
    note(tsc);
    timer_advance_u64(&device_timer, ((uint64_t) (1 + rnd((fraction == 1) ? 60 : 4000)) << 32) | rnd(fraction));
}

/* What a program or a device can do to the PIT. */
static void
access_pit(pit_t *pit)
{
    const int c = rnd(3);

    switch (rnd(9)) {
        case 0:
        case 1:
            pit_write(0x43, (c << 6) | ((1 + rnd(3)) << 4) | rnd(16), pit);
            pit_write(0x40 + c, rnd(rnd(2) ? 16 : 256), pit);
            pit_write(0x40 + c, rnd(2) ? 0 : rnd(16), pit);
            break;
        case 2:
            pit_write(0x40 + c, rnd(32), pit);
            break;
        case 3:
            pit_write(0x43, rnd(2) ? (c << 6) : (0xc0 | rnd(64)), pit);
            break;
        case 4:
            pit_ctr_set_gate(pit, c, rnd(2));
            break;
        case 5:
            pit_ctr_set_using_timer(pit, c, !!rnd(4));
            break;
        case 6:
            if (!rnd(8))
                pit_ctr_set_clock_div(pit, c, 2);
            else if (!rnd(8))
                pit_set_pit_const(pit, ((uint64_t) (5 + rnd(40)) << 32) | rnd(fraction));
            else if (!rnd(8))
                pit_device_reset(pit);
            else
                pit_ctr_set_clock_div(pit, c, 1);
            break;
        default:
            note(pit_read(0x40 + c, pit));
            break;
    }
}

static uint64_t
run(int seed, int every_edge)
{
    pit_t   *pit;
    uint64_t last = 0;

    random_state    = (seed + 1) * 0x9e3779b97f4a7c15ULL;
    hash            = 14695981039346656037ULL;
    is486           = every_edge;
    fraction        = (seed & 1) ? 1 : (1 << 30);
    is386           = !!(seed & 2);
    cycles          = 0;
    PITCONST        = ((uint64_t) (6 + 2 * rnd(12)) << 32) | rnd(fraction);

    timer_init();
    pit = pit_init(&i8254_device);
    for (int c = 0; c < NUM_COUNTERS; c++) {
        pit_ctr_set_gate(pit, c, 1);
        pit_ctr_set_out_func(pit, c, out_changed);
    }
    timer_add(&device_timer, device_timer_over, pit, 0);
    timer_set_delay_u64(&device_timer, 1000ULL << 32);

    /* As exec386_2386() runs: a slice ends after a timer event only. */
    for (int slice = 0; slice < 40; slice++) {
        cycles += 33333;
        while (cycles > 0) {
            const int32_t start  = cycles;
            const int32_t period = (int32_t) (timer_target - tsc) + 1;

            while ((start - cycles) < period) {
                const int32_t before = cycles;

                if (!rnd((seed & 4) ? 2 : 40))
                    access_pit(pit);
                cycles -= 1 + rnd(12);
                if (!rnd(8)) /* A write to a CGA. */
                    cycles -= cycles & 0x0f;
                tsc += before - cycles;
                if (TIMER_VAL_LESS_THAN_VAL(timer_target, tsc)) {
                    events += (timer_target != last);
                    last = timer_target;
                    timer_process();
                }
            }
        }
        note(tsc);
        note(cycles);
    }

    pit_close(pit);
    timer_close();
    return hash;
}

int
main(void)
{
    uint64_t every = 0;
    uint64_t skip  = 0;

    for (int seed = 0; seed < 100; seed++) {
        uint64_t expected;

        events   = 0;
        expected = run(seed, 1);
        every += events;
        events = 0;
        CHECK(run(seed, 0) == expected);
        skip += events;
    }

    /* And some edges must have been left out. */
    CHECK(skip < every);
    return 0;
}
