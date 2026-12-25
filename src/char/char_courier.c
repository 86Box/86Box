/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem.
 *
 *          The modem's own firmware runs on emulated copies of its
 *          processors, either here (see char_courier_board.cpp) or in
 *          CourierEmu, which listens on a TCP port. This is the cable to
 *          it: unlike a plain byte pipe it carries the modem control lines
 *          and the line format, which the firmware's serial Plug and Play,
 *          DTR handling and flow control depend on.
 *
 *          It is the same for both, a stream made of pairs of bytes, a tag
 *          and a value:
 *            0    a data byte
 *            1    to the modem, CHAR_COM_DTR/RTS/BREAK;
 *                 from the modem, CHAR_COM_CTS/DSR/RI/DCD
 *            2-4  to the modem: data bits, parity and stop bits
 *            5-8  to the modem: baud rate, low byte first
 *            9    to the modem, what it should send besides: 1 for its
 *                 lamps, 2 for its speaker; from the modem, the lamps it
 *                 drives itself: AA CD OH MR CS SYN ARQ from bit 0
 *            10   from the modem, a sample of what is on its speaker,
 *                 mu-law at 8000 Hz; none while the speaker is off
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/char.h>
#include <86box/char_courier.h>
#include <86box/char_courier_board.h>
#include <86box/log.h>
#include <86box/modem/modem_common.h>
#include <86box/modem/modem_sound.h>
#include <86box/plat.h>
#include <86box/plat_netsocket.h>
#include <86box/plat_unused.h>
#include <86box/sound.h>
#include <86box/timer.h>

#define TAG_DATA        0
#define TAG_LINES       1
#define TAG_DATA_BITS   2
#define TAG_PARITY      3
#define TAG_STOP_BITS   4
#define TAG_BAUD        5
#define TAG_LAMPS       9
#define TAG_SPEAKER     10

#define WANT_LAMPS      1
#define WANT_SPEAKER    2

#define TX_SIZE         65536
#define RX_SIZE         16384
#define STATUS_EVENTS   64

/* The UART asks for a byte once per bit time. With nothing buffered, going
   to the socket once per character is enough. */
#define IDLE_READS      8

/* The speaker is asked for sound every 20 ms, and starts a few times that
   behind the modem, whose own pace is not that even. */
#define SPEAKER_RATE    8000
#define SPEAKER_LAG     8
#define SPEAKER_SIZE    4096 /* a power of 2 */

#ifdef ENABLE_CHAR_COURIER_LOG
int char_courier_do_log = ENABLE_CHAR_COURIER_LOG;

static void
char_courier_log(void *priv, const char *fmt, ...)
{
    va_list ap;

    if (char_courier_do_log) {
        va_start(ap, fmt);
        log_out(priv, fmt, ap);
        va_end(ap);
    }
}
#else
#    define char_courier_log(priv, fmt, ...)
#endif

enum {
    COURIER_DISCONNECTED = 0,
    COURIER_CONNECTING,
    COURIER_CONNECTED
};

typedef struct {
    void        *log;
    char_port_t *port;
    int          instance;

    /* A modem run here has the first two of these, the other the rest. */
    courier_board_t *board;
    const char      *firmware; /* its file */
    pc_timer_t       timer;
    int              account; /* as the lamps show it */

    char     host[256];
    int      tcp_port;
    SOCKET   sock;
    int      state;
    int      tried;
    uint32_t last_attempt;

    /* The lines as the guest last set them, for a modem that shows up later. */
    uint8_t control;

    uint8_t tx[TX_SIZE];
    size_t  tx_len;

    uint8_t rx[RX_SIZE]; /* data bytes */
    size_t  rx_pos;
    size_t  rx_len;
    int     tag; /* of a record whose value has not arrived, or -1 */
    int     idle_reads;

    /* Each change is shown to the guest for one poll, so that a short pulse
       is not lost. */
    uint8_t status;
    uint8_t status_events[STATUS_EVENTS];
    size_t  status_len;

    void    *speaker;
    int16_t  speaker_buf[SPEAKER_SIZE];
    uint32_t speaker_in;
    uint32_t speaker_out;
    int      speaker_wait;
    double   speaker_pos;     /* between speaker_near[1] and [2] */
    double   speaker_near[4]; /* the samples around the one to play */
} char_courier_t;

/* Read by the user interface. */
static atomic_int lamps_fitted[SERIAL_MAX];
static atomic_int lamps_lit[SERIAL_MAX];

static void
lamps_set(const char_courier_t *dev, int mask, int on)
{
    if (on)
        atomic_fetch_or(&lamps_lit[dev->instance], mask);
    else
        atomic_fetch_and(&lamps_lit[dev->instance], ~mask);
}

int
courier_lamps_take(int port)
{
    const int data = (1 << COURIER_LAMP_RD) | (1 << COURIER_LAMP_SD);

    if ((port < 0) || (port >= SERIAL_MAX) || !atomic_load(&lamps_fitted[port]))
        return -1;

    return atomic_fetch_and(&lamps_lit[port], ~data);
}

/* The lamps the firmware drives, in the order the link carries them. */
static void
lamps_from_modem(const char_courier_t *dev, uint8_t val)
{
    static const uint8_t order[] = { COURIER_LAMP_AA, COURIER_LAMP_CD, COURIER_LAMP_OH, COURIER_LAMP_MR,
                                     COURIER_LAMP_CS, COURIER_LAMP_SYN, COURIER_LAMP_ARQ };

    for (size_t i = 0; i < sizeof(order); i++)
        lamps_set(dev, 1 << order[i], val & (1 << i));
}

/* The lamps wired to the cable. */
static void
lamps_from_cable(const char_courier_t *dev)
{
    lamps_set(dev, 1 << COURIER_LAMP_TR, dev->control & CHAR_COM_DTR);
    lamps_set(dev, 1 << COURIER_LAMP_RS, dev->control & CHAR_COM_RTS);
}

static void
courier_disconnect(char_courier_t *dev)
{
    if (CHAR_FD_VALID(dev->sock))
        plat_netsocket_close(dev->sock);
    dev->sock         = (SOCKET) -1;
    dev->state        = COURIER_DISCONNECTED;
    dev->last_attempt = plat_get_ticks();
    dev->tag          = -1;
    dev->status       = 0;
    dev->status_len   = 0;
    dev->tx_len       = 0;
    dev->speaker_out  = dev->speaker_in;
    /* Received bytes stay: the modem sent them before it went away. */
    atomic_store(&lamps_lit[dev->instance], COURIER_LAMPS_LINK);
    char_update_status(dev->port);
}

static void
courier_flush(char_courier_t *dev)
{
    if ((dev->state != COURIER_CONNECTED) || (dev->tx_len == 0))
        return;

    if (dev->board != NULL) {
        courier_board_send(dev->board, dev->tx, dev->tx_len);
        dev->tx_len = 0;
        return;
    }

    int wouldblock = 0;
    int ret        = plat_netsocket_send(dev->sock, dev->tx, (unsigned int) dev->tx_len, &wouldblock);

    if (ret > 0) {
        dev->tx_len -= ret;
        memmove(dev->tx, &dev->tx[ret], dev->tx_len);
    } else if ((ret < 0) && !wouldblock) {
        char_courier_log(dev->log, "send() error\n");
        courier_disconnect(dev);
    }
}

static int
courier_queue(char_courier_t *dev, uint8_t tag, uint8_t val)
{
    if (dev->state != COURIER_CONNECTED)
        return 0;
    if ((dev->tx_len + 2) > TX_SIZE)
        return 0;

    dev->tx[dev->tx_len++] = tag;
    dev->tx[dev->tx_len++] = val;
    return 1;
}

static void
courier_send_format(char_courier_t *dev)
{
    courier_queue(dev, TAG_DATA_BITS, dev->port->com.data_bits);
    courier_queue(dev, TAG_PARITY, dev->port->com.parity);
    courier_queue(dev, TAG_STOP_BITS, dev->port->com.stop_bits);
    for (int i = 0; i < 4; i++)
        courier_queue(dev, TAG_BAUD + i, (uint8_t) (dev->port->com.baud >> (8 * i)));
}

static void
courier_connected(char_courier_t *dev)
{
    char_courier_log(dev->log, "Connected\n");
    dev->state = COURIER_CONNECTED;
    lamps_set(dev, COURIER_LAMPS_ONLINE, 1);
    lamps_from_cable(dev);

    courier_queue(dev, TAG_LAMPS, WANT_LAMPS | WANT_SPEAKER);
    courier_send_format(dev);
    courier_queue(dev, TAG_LINES, dev->control);
    courier_flush(dev);
    char_update_status(dev->port);
}

/* The modem can be started after the machine, or restarted under it. */
static void
courier_poll_connect(char_courier_t *dev)
{
    if (dev->tcp_port == 0) /* run here */
        return;

    if (dev->state == COURIER_DISCONNECTED) {
        if (dev->tried && ((plat_get_ticks() - dev->last_attempt) < CHAR_RECONNECT_MS))
            return;
        dev->tried        = 1;
        dev->last_attempt = plat_get_ticks();

        dev->sock = plat_netsocket_create(NET_SOCKET_TCP);
        if (!CHAR_FD_VALID(dev->sock))
            return;
        if (plat_netsocket_connect(dev->sock, dev->host, (unsigned short) dev->tcp_port) < 0) {
            plat_netsocket_close(dev->sock);
            dev->sock = (SOCKET) -1;
            return;
        }
        dev->state = COURIER_CONNECTING;
    }

    if (dev->state == COURIER_CONNECTING) {
        int ret = plat_netsocket_connected(dev->sock);

        if (ret > 0)
            courier_connected(dev);
        else if (ret < 0)
            courier_disconnect(dev);
    }
}

static int16_t
ulaw_decode(uint8_t val)
{
    const uint8_t inv    = ~val;
    const int     linear = ((((inv & 0x0f) << 3) + 0x84) << ((inv >> 4) & 0x07)) - 0x84;

    return (int16_t) ((inv & 0x80) ? -linear : linear);
}

static void
courier_record(char_courier_t *dev, uint8_t tag, uint8_t val)
{
    switch (tag) {
        case TAG_DATA:
            dev->rx[dev->rx_len++] = val;
            break;
        case TAG_LINES:
            if (dev->status_len == STATUS_EVENTS)
                dev->status_len--;
            dev->status_events[dev->status_len++] = val & (CHAR_COM_CTS | CHAR_COM_DSR | CHAR_COM_RI | CHAR_COM_DCD);
            break;
        case TAG_LAMPS:
            lamps_from_modem(dev, val);
            break;
        case TAG_SPEAKER:
            /* Too far behind the modem, half of what is waiting goes. */
            if ((dev->speaker_in - dev->speaker_out) == SPEAKER_SIZE)
                dev->speaker_out += SPEAKER_SIZE / 2;
            dev->speaker_buf[dev->speaker_in++ & (SPEAKER_SIZE - 1)] = ulaw_decode(val);
            break;
        default: /* from a later revision */
            break;
    }
}

static void
courier_poll(char_courier_t *dev)
{
    uint8_t buf[8192];

    if (dev->board != NULL) {
        const int account = courier_board_account(dev->board);
        if (account != dev->account) {
            lamps_set(dev, 7 << COURIER_LAMPS_ACCOUNT, 0);
            lamps_set(dev, account << COURIER_LAMPS_ACCOUNT, 1);
            dev->account = account;
        }
    }
    courier_poll_connect(dev);
    courier_flush(dev);
    if (dev->state != COURIER_CONNECTED)
        return;

    dev->rx_len -= dev->rx_pos;
    memmove(dev->rx, &dev->rx[dev->rx_pos], dev->rx_len);
    dev->rx_pos = 0;

    /* Data not read by the guest yet holds the modem back. */
    if ((RX_SIZE - dev->rx_len) < sizeof(buf))
        return;

    int wouldblock = 0;
    int ret;

    if (dev->board != NULL) {
        ret        = (int) courier_board_receive(dev->board, buf, sizeof(buf));
        wouldblock = 1;
    } else
        ret = plat_netsocket_receive(dev->sock, buf, sizeof(buf), &wouldblock);

    if (((ret == 0) && (dev->board == NULL)) || ((ret < 0) && !wouldblock)) {
        char_courier_log(dev->log, "Modem gone\n");
        courier_disconnect(dev);
        return;
    }

    for (int i = 0; i < ret; i++) {
        if (dev->tag < 0)
            dev->tag = buf[i];
        else {
            courier_record(dev, dev->tag, buf[i]);
            dev->tag = -1;
        }
    }
}

static size_t
char_courier_read(uint8_t *buf, size_t len, void *priv)
{
    char_courier_t *dev = (char_courier_t *) priv;

    if (dev->rx_pos == dev->rx_len) {
        if (++dev->idle_reads < IDLE_READS)
            return 0;
        dev->idle_reads = 0;
        courier_poll(dev);
    }

    if (len > (dev->rx_len - dev->rx_pos))
        len = dev->rx_len - dev->rx_pos;
    if (len > 0) {
        memcpy(buf, &dev->rx[dev->rx_pos], len);
        dev->rx_pos += len;
        /* More may be waiting behind it. */
        dev->idle_reads = IDLE_READS;
        lamps_set(dev, 1 << COURIER_LAMP_RD, dev->state == COURIER_CONNECTED);
    }

    return len;
}

static size_t
char_courier_write(uint8_t *buf, size_t len, void *priv)
{
    char_courier_t *dev = (char_courier_t *) priv;
    size_t          n   = 0;

    while ((n < len) && courier_queue(dev, TAG_DATA, buf[n]))
        n++;
    courier_flush(dev);
    if (n > 0)
        lamps_set(dev, 1 << COURIER_LAMP_SD, dev->state == COURIER_CONNECTED);

    return n;
}

static uint32_t
char_courier_status(void *priv)
{
    char_courier_t *dev = (char_courier_t *) priv;

    courier_poll(dev);
    if (dev->state != COURIER_CONNECTED)
        return CHAR_DISCONNECTED;

    if (dev->status_len > 0) {
        dev->status = dev->status_events[0];
        dev->status_len--;
        memmove(dev->status_events, &dev->status_events[1], dev->status_len);
    }

    return dev->status;
}

static void
char_courier_control(uint32_t flags, void *priv)
{
    char_courier_t *dev = (char_courier_t *) priv;

    dev->control = flags & (CHAR_COM_DTR | CHAR_COM_RTS | CHAR_COM_BREAK);
    if (dev->state != COURIER_CONNECTED)
        return;

    lamps_from_cable(dev);
    if (!courier_queue(dev, TAG_LINES, dev->control)) {
        /* The modem has stopped reading; a lost edge would leave it with the
           wrong idea of the lines, where a new connection starts afresh. */
        courier_disconnect(dev);
        return;
    }
    courier_flush(dev);
}

static void
char_courier_port_config(void *priv)
{
    char_courier_t *dev = (char_courier_t *) priv;

    courier_send_format(dev);
    courier_flush(dev);
}

static void
courier_speaker(int32_t *buffer, uint16_t len, void *priv)
{
    char_courier_t *dev = (char_courier_t *) priv;

    /* A guest that has no use for the port does not poll it. */
    courier_poll(dev);

    double *s = dev->speaker_near;

    if ((dev->speaker_in != dev->speaker_out) && (dev->speaker_wait < SPEAKER_LAG))
        dev->speaker_wait++;

    for (uint16_t i = 0; i < len; i++) {
        dev->speaker_pos += (double) SPEAKER_RATE / sound_sample_rate;
        while (dev->speaker_pos >= 1.0) {
            dev->speaker_pos -= 1.0;
            memmove(s, &s[1], 3 * sizeof(double));
            s[3] = 0.0;
            if (dev->speaker_out == dev->speaker_in)
                dev->speaker_wait = 0; /* one gap, not a row of them */
            else if (dev->speaker_wait == SPEAKER_LAG)
                s[3] = dev->speaker_buf[dev->speaker_out++ & (SPEAKER_SIZE - 1)];
        }

        /* Catmull-Rom */
        const double  x   = dev->speaker_pos;
        const int32_t out = (int32_t) (s[1] + 0.5 * x * (s[2] - s[0] + x * (2.0 * s[0] - 5.0 * s[1] + 4.0 * s[2] - s[3] + x * (3.0 * (s[1] - s[2]) + s[3] - s[0]))));

        buffer[i << 1] += out;
        buffer[(i << 1) + 1] += out;
    }
}

static void
courier_board_timer(void *priv)
{
    char_courier_t *dev = (char_courier_t *) priv;

    timer_on_auto(&dev->timer, 1000.0);
    courier_board_tick(dev->board);
}

/* What the user has set, as the mask courier_board_open() takes. */
static unsigned
courier_switches(void)
{
    static const struct {
        const char *name;
        unsigned    mask;
    } switches[] = {
        { "sw_dtr",         0x100 },
        { "sw_noanswer",    0x004 },
        { "sw_noecho",      0x008 },
        { "sw_numeric",     0x002 },
        { "sw_quietanswer", 0x010 },
        { "sw_factory",     0x080 }
    };
    unsigned mask = device_get_config_int("sw_quiet") ? 0x000 : 0x001;

    for (size_t i = 0; i < (sizeof(switches) / sizeof(switches[0])); i++)
        if (device_get_config_int(switches[i].name))
            mask |= switches[i].mask;

    return mask;
}

/* com_port counts from 1, and is 0 for the internal modem. */
static char_courier_t *
courier_create(const device_t *info, int instance, int com_port)
{
    char_courier_t *dev = (char_courier_t *) calloc(1, sizeof(char_courier_t));

    dev->instance = instance;
    dev->sock     = (SOCKET) -1;
    dev->tag      = -1;

    if (device_get_config_int("link")) {
        dev->tcp_port = device_get_config_int("port");
        snprintf(dev->host, sizeof(dev->host), "%s", device_get_config_string("host"));
    } else {
        const int line = device_get_config_int("line");
        char      nvr_name[32];

        COURIER_NVR_NAME(nvr_name, com_port);
        const courier_line_t settings = {
            .number   = device_get_config_string("number"),
            .internet = (line == COURIER_LINE_OUTSIDE) ? device_get_config_string("internet_number") : NULL,
            .direct   = device_get_config_int("direct"),
            .others   = device_get_config_int("others"),
            .hosts    = device_get_config_string("other_hosts"),
            .sip_server   = (line == COURIER_LINE_SIP) ? device_get_config_string("sip_server") : NULL,
            .sip_user     = device_get_config_string("sip_user"),
            .sip_password = device_get_config_string("sip_password"),
            .sip_port     = device_get_config_int("sip_port"),
            .sip_alaw     = device_get_config_int("sip_law")
        };
        dev->firmware = device_get_bios_file(info, device_get_config_bios("firmware"), 0);
        dev->board    = courier_board_open(dev->firmware, nvr_name, com_port == 0, courier_switches(),
                                           (line != COURIER_LINE_NONE) ? &settings : NULL);
    }

    atomic_store(&lamps_lit[instance], (dev->tcp_port != 0) ? COURIER_LAMPS_LINK : 0);
    atomic_store(&lamps_fitted[instance], 1);

    dev->speaker = sound_source_add_stream(I_NORMAL, courier_speaker, dev);

    return dev;
}

/* The modem is on its port. */
static void
courier_start(char_courier_t *dev)
{
    dev->log = char_log_open(dev->port, "Courier");

    if (dev->board != NULL) {
        courier_connected(dev);
        timer_add(&dev->timer, courier_board_timer, dev, 0);
        timer_on_auto(&dev->timer, 1000.0);
    } else if (dev->tcp_port == 0)
        pclog("Courier: %s or %s is missing, or not what it should be\n", dev->firmware, COURIER_ROM_DSP);
}

void
courier_close(void *priv)
{
    char_courier_t *dev = (char_courier_t *) priv;

    atomic_store(&lamps_fitted[dev->instance], 0);
    sound_source_remove(dev->speaker);
    if (dev->board != NULL) {
        timer_stop(&dev->timer);
        courier_board_close(dev->board);
    }
    if (CHAR_FD_VALID(dev->sock))
        plat_netsocket_close(dev->sock);
    log_close(dev->log);
    free(dev);
}

void *
courier_internal_open(const device_t *info, char_port_t *port, int instance)
{
    char_courier_t *dev = courier_create(info, instance, 0);

    port->type                = CHAR_PORT_COM;
    port->attached            = 1;
    port->chardev.read        = char_courier_read;
    port->chardev.write       = char_courier_write;
    port->chardev.status      = char_courier_status;
    port->chardev.control     = char_courier_control;
    port->chardev.port_config = char_courier_port_config;
    port->chardev.priv        = dev;

    dev->port = port;
    courier_start(dev);

    return dev;
}

static void *
char_courier_init(const device_t *info)
{
    char_courier_t *dev = courier_create(info, device_get_instance() - 1, device_get_instance());

    dev->port = char_attach(0, char_courier_read, char_courier_write, char_courier_status,
                            char_courier_control, char_courier_port_config, dev);
    courier_start(dev);

    return dev;
}

// clang-format off
static const device_config_t char_courier_config[] = {
    COURIER_CONFIG("5550101")
};
// clang-format on

const device_t char_courier_com_device = {
    .name          = "USRobotics Courier V.Everything",
    .internal_name = "courier",
    .flags         = DEVICE_COM | DEVICE_HOTPLUG,
    .local         = 0,
    .init          = char_courier_init,
    .close         = courier_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = char_courier_config
};
