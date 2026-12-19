/* Exercise the production registration, removal and input dispatch helpers. */
#include "../../src/sound/midi.c"

static unsigned checks, failures;
static unsigned clock_reads;
static unsigned route_instance;
#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                \
        }                                                              \
    } while (0)

typedef struct {
    unsigned messages, sysex, sysex_bytes;
} receiver_t;

void
fatal(const char *fmt, ...)
{
    (void) fmt;
    abort();
}
uint64_t tsc, TIMER_USEC = 1ULL << 32;
void (pclog)(const char *fmt, ...) { (void) fmt; }
void timer_add(UNUSED(pc_timer_t *t), UNUSED(void (*cb)(void *)), UNUSED(void *priv), UNUSED(int start)) { abort(); }
void timer_disable(pc_timer_t *t) { t->flags &= ~TIMER_ENABLED; }
void timer_enable(pc_timer_t *t) { t->flags |= TIMER_ENABLED; }
void timer_on_auto(UNUSED(pc_timer_t *t), UNUSED(double period)) { abort(); }
void timer_stop(UNUSED(pc_timer_t *t)) { abort(); }
const device_t device_none = { .name = "None", .internal_name = "none" };
const device_t opl4_midi_device = { .name = "OPL4", .internal_name = "opl4" };
int
device_available(const device_t *dev)
{
    (void) dev;
    abort();
}
void *
device_add(const device_t *dev)
{
    (void) dev;
    abort();
}
void
device_close(const device_t *dev)
{
    (void) dev;
    abort();
}
const char *
device_get_internal_name(const device_t *dev)
{
    (void) dev;
    abort();
}
void
sound_output_close(void)
{
    abort();
}
void
sound_output_init(void)
{
    abort();
}
uint32_t
plat_get_ticks(void)
{
    clock_reads++;
    return 0;
}

void
input_route_owner_key(char *key, size_t size, const char *port)
{
    snprintf(key, size, "card@%u%s", route_instance, port);
}

uint32_t
input_route_midi(const char *key)
{
    if (!strncmp(key, "card@0", 6))
        return 0x1ffff;
    if (!strcmp(key, "card@1/midi"))
        return 1u << 0;
    if (!strcmp(key, "card@1/mpu"))
        return 1u << 9;
    if (!strcmp(key, "card@2/mpu"))
        return (1u << 0) | 0x10000;
    return 0;
}

bool
input_route_monitor_midi_message(uint8_t status)
{
    (void) status;
    return false;
}

const device_context_t *
device_context_get_owner(void)
{
    static const device_context_t owner;
    return &owner;
}
void
plat_delay_ms(uint32_t delay)
{
    (void) delay;
    abort();
}
static int
room(void *priv)
{
    (void) priv;
    return 1024;
}
static int
other_room(void *priv)
{
    (void) priv;
    return 1024;
}
static void
receive(void *priv, uint8_t *msg, uint32_t len)
{
    receiver_t *r = priv;
    CHECK(len == 3 && msg[0] == 0x90 && msg[1] == 60 && msg[2] == 100);
    r->messages++;
}
static void
other_receive(void *priv, uint8_t *msg, uint32_t len)
{
    receive(priv, msg, len);
}
static int
receive_sysex(void *priv, uint8_t *msg, uint32_t len, int abort)
{
    receiver_t *r = priv;
    const uint8_t expected = (r->sysex_bytes++ & 1u) ? 0xf7 : 0xf0;
    CHECK(!abort && len == 1 && msg[0] == expected);
    if (expected == 0xf7)
        r->sysex++;
    return 0;
}
static int
other_sysex(void *priv, uint8_t *msg, uint32_t len, int abort)
{
    return receive_sysex(priv, msg, len, abort);
}
static void
attach(receiver_t *r)
{
    midi_in_handler(1, receive, receive_sysex, room, r);
}
static void
detach(receiver_t *r)
{
    midi_in_handler(0, receive, receive_sysex, room, r);
}
static void
dispatch(void)
{
    uint8_t message[] = { 0x90, 60, 100 }, sysex[] = { 0xf0, 0xf7 };
    midi_in_msg(message, sizeof(message));
    midi_in_sysex(sysex, sizeof(sysex));
    for (unsigned i = 0; i < 3; ++i)
        midi_in_poll(NULL);
}

static int
receive_long_sysex(void *priv, uint8_t *msg, uint32_t len, int abort)
{
    static const uint8_t expected[] = { 0xf0, 1, 2, 3, 0xf7 };
    unsigned *bytes = priv;
    CHECK(!abort && len == 1 && msg[0] == expected[*bytes % sizeof(expected)]);
    ++*bytes;
    return 0;
}

static void
check_queue_wrap(void)
{
    unsigned bytes = 0;
    midi_in_handler(1, NULL, receive_long_sysex, NULL, &bytes);
    for (unsigned i = 0; i < MIDI_IN_QUEUE_SIZE + 1; ++i) {
        uint8_t packet[] = { 0xf0, 1, 2, 3, 0xf7 };
        midi_in_sysex(packet, sizeof(packet));
        packet[1] = 0;
        for (size_t j = 0; j < sizeof(packet); ++j)
            midi_in_poll(NULL);
    }
    CHECK(bytes == (MIDI_IN_QUEUE_SIZE + 1) * 5);
    CHECK(atomic_load(&midi_in_queue_head) == atomic_load(&midi_in_queue_tail));
    CHECK(clock_reads == 0);
    midi_in_handlers_clear();
}

static void
record_channels(void *priv, uint8_t *msg, uint32_t len)
{
    unsigned *channels = priv;
    CHECK(len == 3 && (msg[0] & 0xf0) == 0x90 && msg[1] == 60);
    *channels |= 1u << (msg[0] & 0xf);
}

static void
check_independent_card_routes(void)
{
    unsigned first_midi = 0, first_mpu = 0, second_midi = 0, second_mpu = 0;
    route_instance = 1;
    midi_in_handler(1, record_channels, NULL, NULL, &first_midi);
    midi_in_mpu_handler(1, record_channels, NULL, NULL, &first_mpu);
    route_instance = 2;
    midi_in_handler(1, record_channels, NULL, NULL, &second_midi);
    midi_in_mpu_handler(1, record_channels, NULL, NULL, &second_mpu);

    uint8_t channel_messages[][3] = { { 0x90, 60, 100 }, { 0x99, 60, 100 }, { 0x92, 60, 100 } };
    for (unsigned i = 0; i < sizeof(channel_messages) / sizeof(*channel_messages); ++i) {
        midi_in_msg(channel_messages[i], sizeof(channel_messages[i]));
        midi_in_poll(NULL);
    }
    CHECK(first_midi == (1u << 0));
    CHECK(first_mpu == (1u << 9));
    CHECK(second_midi == 0);
    CHECK(second_mpu == (1u << 0));

    receiver_t allowed = { 0 }, blocked = { 0 };
    midi_in_mpu_handler(1, NULL, receive_sysex, NULL, &allowed);
    route_instance = 1;
    midi_in_mpu_handler(1, NULL, receive_sysex, NULL, &blocked);
    uint8_t sysex[] = { 0xf0, 0xf7 };
    midi_in_sysex(sysex, sizeof(sysex));
    midi_in_poll(NULL);
    midi_in_poll(NULL);
    CHECK(allowed.sysex == 1 && blocked.sysex_bytes == 0);
    midi_in_handlers_clear();
    route_instance = 0;
}

static void
check_chain(receiver_t **expected, unsigned count)
{
    midi_in_handler_t *node = mih_first, *previous = NULL;
    for (unsigned i = 0; i < count; i++) {
        CHECK(node != NULL);
        if (!node)
            return;
        CHECK((void *) node->priv == expected[i] && node->prev == previous);
        previous = node;
        node     = node->next;
    }
    CHECK(node == NULL && mih_last == previous);
}

int
main(void)
{
    receiver_t a = { 0 }, b = { 0 }, c = { 0 }, absent = { 0 };
    attach(&a);
    attach(&b);
    attach(&c);
    check_chain((receiver_t *[]) { &a, &b, &c }, 3);
    dispatch();
    CHECK(a.messages == 1 && b.messages == 1 && c.messages == 1);
    CHECK(a.sysex == 1 && b.sysex == 1 && c.sysex == 1);

    /* Missing or mismatched identities must return without deleting nodes. */
    detach(&absent);
    midi_in_handler(0, other_receive, receive_sysex, room, &b);
    midi_in_handler(0, receive, other_sysex, room, &b);
    midi_in_handler(0, receive, receive_sysex, other_room, &b);
    check_chain((receiver_t *[]) { &a, &b, &c }, 3);

    detach(&b); /* Middle, while preserving both neighbors. */
    check_chain((receiver_t *[]) { &a, &c }, 2);
    dispatch();
    CHECK(a.messages == 2 && b.messages == 1 && c.messages == 2);
    CHECK(a.sysex == 2 && b.sysex == 1 && c.sysex == 2);
    detach(&c); /* Tail, then append again to the surviving list. */
    check_chain((receiver_t *[]) { &a }, 1);
    attach(&b);
    check_chain((receiver_t *[]) { &a, &b }, 2);
    detach(&a); /* Head, while preserving its successor. */
    check_chain((receiver_t *[]) { &b }, 1);
    dispatch();
    CHECK(a.messages == 2 && b.messages == 2 && c.messages == 2);
    CHECK(a.sysex == 2 && b.sysex == 2 && c.sysex == 2);
    detach(&b); /* The only remaining node. */
    check_chain(NULL, 0);
    detach(&b);
    dispatch();
    CHECK(b.messages == 2 && b.sysex == 2);

    /* Preserve removal of all registrations with exactly this identity. */
    attach(&a);
    attach(&a);
    attach(&b);
    detach(&a);
    check_chain((receiver_t *[]) { &b }, 1);
    attach(&c);
    midi_in_handlers_clear();
    check_chain(NULL, 0);
    dispatch();
    CHECK(b.messages == 2 && c.messages == 2);
    check_queue_wrap();
    check_independent_card_routes();
    printf("MIDI handlers: %u checks, %u failures\n", checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
