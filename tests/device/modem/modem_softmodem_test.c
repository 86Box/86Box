/*
 * 86Box    A hypervisor and IBM PC system emulator.
 *
 *          Softmodem data layer tests. The line, the network and the
 *          logins are stand-ins; SLIP and CSLIP are the real ones.
 */
#include "../../../src/device/modem/modem_softmodem.c"

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        return 1; \
    } \
} while (0)

/* The line: v90modem's queue, and what the guest has got. */
static int     line_used;
static int     line_speed; /* bytes in a block of 20 ms */
static int     line_ended;
static uint8_t guest[65536];
static int     guest_count;

/* The network. */
static uint8_t server_data[65536];
static int     server_count;
static int     server_pos;
static bool    server_closed;
static uint8_t sent[256];
static int     sent_count;
static int     packets;
static int     packet_len;

uint64_t TIMER_USEC;

int v90m_put_space(void) { return 8192 - line_used; }
int v90m_put_used(void) { return line_used; }
bool v90m_is_hungup(void) { return false; }
void v90m_end_call(void) { line_ended++; }
void v90m_init(UNUSED(int verbose)) { }
bool v90m_claim(UNUSED(const v90m_callbacks_t *cbs)) { return true; }
void v90m_destroy(void) { }
void v90m_set_v8bis(UNUSED(bool enabled)) { }
void v90m_start_call(UNUSED(int law), UNUSED(const char *mode), UNUSED(bool originate)) { }
v90m_dtmf_t *v90m_dtmf_create(UNUSED(v90m_dtmf_cb_t cb), UNUSED(void *priv)) { return NULL; }
void v90m_dtmf_destroy(UNUSED(v90m_dtmf_t *dtmf)) { }
void v90m_dtmf_reset(UNUSED(v90m_dtmf_t *dtmf)) { }
void v90m_dtmf_rx(UNUSED(v90m_dtmf_t *dtmf), UNUSED(const int16_t *amp), UNUSED(int samples)) { }
int v90m_dtmf_active(UNUSED(v90m_dtmf_t *dtmf)) { return 0; }

int
v90m_put_data(const uint8_t *buf, int len)
{
    memcpy(&guest[guest_count], buf, (size_t) len);
    guest_count += len;
    line_used += len;
    return len;
}

void
v90m_process_block(UNUSED(const int16_t *rx_8k), UNUSED(int16_t *tx_8k), UNUSED(int samples), UNUSED(int law))
{
    line_used -= line_used < line_speed ? line_used : line_speed;
}

int
plat_netsocket_receive(UNUSED(SOCKET socket), unsigned char *data, unsigned int size, int *wouldblock)
{
    int n = server_count - server_pos;

    if (n > (int) size)
        n = (int) size;
    memcpy(data, &server_data[server_pos], (size_t) n);
    server_pos += n;
    *wouldblock = !n && !server_closed;
    return n ? n : (server_closed ? 0 : -1);
}

int
plat_netsocket_send(UNUSED(SOCKET socket), const unsigned char *data, unsigned int size, UNUSED(int *wouldblock))
{
    for (unsigned int i = 0; i < size && sent_count < (int) sizeof(sent); i++)
        sent[sent_count++] = data[i];
    return (int) size;
}

SOCKET plat_netsocket_create(UNUSED(int type)) { return (SOCKET) -1; }
SOCKET plat_netsocket_create_server(UNUSED(int type), UNUSED(unsigned short port)) { return (SOCKET) -1; }
void plat_netsocket_close(UNUSED(SOCKET socket)) { }
SOCKET plat_netsocket_accept(UNUSED(SOCKET socket)) { return (SOCKET) -1; }
int plat_netsocket_connected(UNUSED(SOCKET socket)) { return 1; }
int plat_netsocket_connect(UNUSED(SOCKET socket), UNUSED(const char *hostname), UNUSED(unsigned short port)) { return 0; }

void
network_tx(UNUSED(netcard_t *card), UNUSED(uint8_t *data), int len)
{
    packets++;
    packet_len = len;
}

netcard_t *network_attach_modem(UNUSED(void *card_drv), UNUSED(uint8_t *mac), UNUSED(NETRXCB rx)) { return NULL; }
void netcard_close(UNUSED(netcard_t *card)) { }

ppp_ctx_t *
ppp_init(UNUSED(void *modem), UNUSED(void *log), UNUSED(void (*serial_push)(void *, const uint8_t *, int)),
         UNUSED(void (*network_send_ip)(void *, const uint8_t *, int)))
{
    return NULL;
}
void ppp_close(UNUSED(ppp_ctx_t *ctx)) { }
bool ppp_ipv6_ready(UNUSED(const ppp_ctx_t *ctx)) { return false; }
void ppp_mppe_set_policy(UNUSED(ppp_ctx_t *ctx), UNUSED(uint32_t bitmask), UNUSED(uint8_t format)) { }
void ppp_multilink_configure(UNUSED(ppp_ctx_t *ctx), UNUSED(const char *group)) { }
void ppp_rx_byte(ppp_ctx_t *ctx, UNUSED(uint8_t byte)) { ctx->state = PPP_STATE_DEAD; }
void ppp_start(UNUSED(ppp_ctx_t *ctx)) { }
void ppp_timer_tick(UNUSED(ppp_ctx_t *ctx)) { }
void ppp_wrap_ip(UNUSED(ppp_ctx_t *ctx), UNUSED(const uint8_t *ip_pkt), UNUSED(int len)) { }
void ppp_wrap_ip6(UNUSED(ppp_ctx_t *ctx), UNUSED(const uint8_t *ip_pkt), UNUSED(int len)) { }

slip_auth_ctx_t *
slip_auth_init(UNUSED(void *modem), UNUSED(void *log), UNUSED(void (*serial_push)(void *, const uint8_t *, int)),
               UNUSED(const char *username), UNUSED(const char *password))
{
    return NULL;
}
void slip_auth_close(UNUSED(slip_auth_ctx_t *ctx)) { }
bool slip_auth_rx_byte(UNUSED(slip_auth_ctx_t *ctx), UNUSED(uint8_t byte)) { return false; }
void slip_auth_start(UNUSED(slip_auth_ctx_t *ctx)) { }
bool slip_auth_tick(UNUSED(slip_auth_ctx_t *ctx)) { return false; }

void
modem_ras_decoder_init(UNUSED(modem_ras_decoder_t *decoder), UNUSED(modem_ras_frame_callback_t callback),
                       UNUSED(modem_ras_event_callback_t event_callback), UNUSED(void *priv))
{
}
void modem_ras_rx_byte(UNUSED(modem_ras_decoder_t *decoder), UNUSED(uint8_t byte)) { }

void modem_line_tone_init(UNUSED(modem_line_tone_t *lt), UNUSED(int region), UNUSED(int rate)) { }
int modem_line_tone_ring_on(UNUSED(int region), UNUSED(uint32_t ms)) { return 0; }
int16_t modem_line_tone_sample(UNUSED(modem_line_tone_t *lt)) { return 0; }
void modem_line_tone_set_state(UNUSED(modem_line_tone_t *lt), UNUSED(int state)) { }
int modem_sound_region_law(UNUSED(int region)) { return 0; }
int modem_sound_resolve_region(int region) { return region; }
void modem_sound_softmodem(UNUSED(int active)) { }

int device_get_config_int(UNUSED(const char *name)) { return 0; }
int device_get_config_int_ex(UNUSED(const char *name), int def) { return def; }
const char *device_get_config_string(UNUSED(const char *name)) { return NULL; }
FILE *plat_fopen(UNUSED(const char *path), UNUSED(const char *mode)) { return NULL; }
void timer_add(UNUSED(pc_timer_t *timer), UNUSED(void (*callback)(void *priv)), UNUSED(void *priv), UNUSED(int start_timer)) { }
void timer_enable(UNUSED(pc_timer_t *timer)) { }
void timer_disable(UNUSED(pc_timer_t *timer)) { }
void timer_on_auto(UNUSED(pc_timer_t *timer), UNUSED(double period)) { }

void *log_open(UNUSED(const char *dev_name)) { return NULL; }
void log_close(UNUSED(void *priv)) { }
void log_out(UNUSED(void *priv), UNUSED(const char *fmt), UNUSED(va_list args)) { }
void pclog(UNUSED(const char *fmt), ...) { }

void
fatal(const char *fmt, ...)
{
    fputs(fmt, stderr);
    exit(1);
}

static modem_softmodem_t *
online(bool local_ip)
{
    modem_softmodem_t *sm = (modem_softmodem_t *) calloc(1, sizeof(modem_softmodem_t));

    line_used = line_ended = guest_count = 0;
    line_speed    = 84; /* 33600 bits a second */
    server_count  = 0;
    server_pos    = 0;
    server_closed = false;
    sent_count = packets = packet_len = 0;

    fifo8_create(&sm->rx_data, MODEM_DATA_FIFO_SIZE);
    sm->state        = SM_STATE_V90_DATA;
    sm->off_hook     = true;
    sm->data_active  = true;
    sm->is_local_ip  = local_ip;
    sm->clientsocket = local_ip ? (SOCKET) -1 : (SOCKET) 1;
    sm->serversocket = sm->waitingclientsocket = (SOCKET) -1;
    sm->tcp_connected = !local_ip;
    sm->v90m_active   = true;
    return sm;
}

/* Returns the time until the call ended, or -1. */
static int
run(modem_softmodem_t *sm, int ms)
{
    int16_t tx[SM_BLOCK_8K] = { 0 };
    int16_t rx[SM_BLOCK_8K];

    for (int i = 1; i <= ms; i++) {
        sm_tick_1ms(sm);
        if (!(i % 20))
            sm_process_block_8k(sm, tx, rx);
        if (sm->state == SM_STATE_HUNGUP)
            return i;
    }
    return -1;
}

static void
finish(modem_softmodem_t *sm)
{
    fifo8_destroy(&sm->rx_data);
    free(sm);
}

static int
test_data_before_hangup(void)
{
    modem_softmodem_t *sm = online(false);
    int                ended;

    sm_v90_on_connected(sm, 33600, 33600, 33600, "V34");
    sm->clientsocket = (SOCKET) 1;
    sm->data_active  = true;
    server_count     = 21000;
    for (int i = 0; i < server_count; i++)
        server_data[i] = (uint8_t) (i * 7);
    server_closed = true;

    ended = run(sm, 30000);
    CHECK(guest_count == server_count);
    CHECK(!memcmp(guest, server_data, (size_t) server_count));
    CHECK(line_used == 0);
    CHECK(line_ended == 1);
    /* 21000 bytes take 5 s, and what error control has on its way 1.5 s. */
    CHECK(ended > 6000 && ended < 7500);
    finish(sm);
    return 0;
}

static int
test_hangup_with_stalled_guest(void)
{
    modem_softmodem_t *sm = online(false);
    int                ended;

    line_speed    = 0;
    server_count  = 1000;
    server_closed = true;
    ended         = run(sm, 30000);
    CHECK(ended > SM_CLOSING_STALL_MS && ended < SM_CLOSING_STALL_MS + 100);
    CHECK(line_ended == 1);
    finish(sm);
    return 0;
}

static int
test_ppp_close(void)
{
    modem_softmodem_t *sm  = online(true);
    ppp_ctx_t         *ppp = (ppp_ctx_t *) calloc(1, sizeof(ppp_ctx_t));

    sm->ppp_ctx    = ppp;
    sm->ppp_active = true;
    sm_push_downstream(sm, (const uint8_t *) "Terminate-Ack", 13);
    sm_handle_upstream_byte(sm, 0x7e);
    CHECK(sm->state == SM_STATE_V90_DATA);
    sm_handle_upstream_byte(sm, 0x7e); /* goes nowhere */
    CHECK(run(sm, 10000) > 0);
    CHECK(guest_count == 13);
    CHECK(line_ended == 1);
    free(ppp);
    finish(sm);
    return 0;
}

static int
test_telnet(void)
{
    static const uint8_t server[] = {
        'a', 255, 250, 24, 1, 255, 255, 240, 255, 240, /* SB with a 255 and a 240 in it */
        'b', 255, 255, 'c'
    };
    static const uint8_t expected[] = { 'a', 'b', 255, 'c' };
    static const uint8_t doubled[]  = { 'x', 255, 255, 'y' };

    for (int split = 0; split < 2; split++) {
        modem_softmodem_t *sm = online(false);

        sm->telnet_mode = 1;
        if (split) {
            for (size_t i = 0; i < sizeof(server); i++)
                sm_process_telnet(sm, &server[i], 1);
        } else
            sm_process_telnet(sm, server, sizeof(server));
        CHECK(fifo8_num_used(&sm->rx_data) == sizeof(expected));
        for (size_t i = 0; i < sizeof(expected); i++)
            CHECK(fifo8_pop(&sm->rx_data) == expected[i]);

        sm_handle_upstream_byte(sm, 'x');
        sm_handle_upstream_byte(sm, 255);
        sm_handle_upstream_byte(sm, 'y');
        run(sm, 2);
        CHECK(sent_count == sizeof(doubled) && !memcmp(sent, doubled, sizeof(doubled)));

        sm->telnet_mode = 0;
        sent_count      = 0;
        sm_handle_upstream_byte(sm, 255);
        run(sm, 2);
        CHECK(sent_count == 1);
        finish(sm);
    }
    return 0;
}

static int
test_long_slip_frame(void)
{
    modem_softmodem_t *sm = online(true);

    sm->card = (netcard_t *) calloc(1, sizeof(netcard_t));
    for (int i = 0; i < 70000; i++)
        sm_handle_upstream_byte(sm, 'U');
    sm_handle_upstream_byte(sm, SLIP_END);
    CHECK(packets == 0);

    for (int i = 0; i < 40; i++)
        sm_handle_upstream_byte(sm, i ? 0 : 0x45);
    sm_handle_upstream_byte(sm, SLIP_END);
    CHECK(packets == 1);
    CHECK(packet_len == 54);
    free(sm->card);
    finish(sm);
    return 0;
}

int
main(void)
{
    int failed = 0;

    failed |= test_data_before_hangup();
    failed |= test_hangup_with_stalled_guest();
    failed |= test_ppp_close();
    failed |= test_telnet();
    failed |= test_long_slip_frame();
    return failed;
}
