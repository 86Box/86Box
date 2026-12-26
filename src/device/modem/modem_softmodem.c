/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          AC'97 softmodem backend integrating in-tree v90modem with
 *          regional PSTN line tones, SpanDSP DTMF decoding, polyphase
 *          rate conversion, and the shared PPP/SLIP/CSLIP/RAS/TCP data layer.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2026 RichardG.
 */
#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <stdarg.h>

#ifndef _WIN32
#    include <arpa/inet.h>
#    include <sys/socket.h>
#endif

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/fifo8.h>
#include <86box/log.h>
#include <86box/timer.h>
#include <86box/network.h>
#include <86box/network/net_vserver_config.h>
#include <86box/plat.h>
#include <86box/plat_netsocket.h>
#include <86box/plat_unused.h>

#include <86box/modem/modem_common.h>
#include <86box/modem/modem_cslip.h>
#include <86box/modem/modem_ppp.h>
#include <86box/modem/modem_ras.h>
#include <86box/modem/modem_slip.h>
#include <86box/modem/modem_slip_auth.h>
#include <86box/modem/modem_sound.h>
#include <86box/modem/modem_softmodem.h>

#ifdef ENABLE_VSERVER
#    include <86box/network/net_vserver.h>
#    ifdef ENABLE_VSERVER_NETBEUI
#        include <86box/network/net_nbf.h>
#        include <86box/modem/modem_nbfcp.h>
#    endif
#    ifdef ENABLE_VSERVER_IPX
#        include <86box/network/net_ipx.h>
#        include <86box/modem/modem_ipxcp.h>
#    endif
#    ifdef ENABLE_VSERVER_PPTP
#        include <86box/modem/modem_pptp.h>
#        ifdef ENABLE_VSERVER_NETBEUI
#            define SM_PPTP_NETBEUI true
#        else
#            define SM_PPTP_NETBEUI false
#        endif
#        ifdef ENABLE_VSERVER_IPX
#            define SM_PPTP_IPX true
#        else
#            define SM_PPTP_IPX false
#        endif
#    endif
#endif

#include "v90modem/v90modem_bridge.h"

#ifndef M_PI
#    define M_PI 3.14159265358979323846
#endif

#define SM_LINE_RATE          8000
#define SM_BLOCK_8K           160   /* 20 ms at 8000 Hz */
#define SM_RS_HALF            32    /* 65-tap Blackman windowed-sinc */
#define SM_RS_TAPS            (2 * SM_RS_HALF + 1)
#define SM_RS_MAX_PHASES      64
#define SM_RX_RING_SIZE       2048
#define SM_RX_HIST_SIZE       640   /* 80 ms at 8000 Hz */
#define SM_V90_TX_WATERMARK   4096  /* keep ~0.6s in v90modem ring to prevent bufferbloat */
#define SM_RX_BACKPRESSURE    8192  /* pause SLiRP delivery when downstream FIFO >= 8 KB */
#define SM_DIAL_TIMEOUT_MS    1500
#define SM_TCP_TX_BUF_SIZE    65536
#define SM_EARLY_RX_BUF_SIZE  4096
#define SM_GPIO_LINE1_OH      0x0001
#define SM_GPIO_LINE1_RI      0x0002
#define SM_GPIO_LINE1_LCS     0x0008

#ifdef ENABLE_VSERVER
#    ifdef ENABLE_VSERVER_WINS
#        define SM_VSERVER_WINS_ENABLED true
#    else
#        define SM_VSERVER_WINS_ENABLED false
#    endif
#    ifdef ENABLE_VSERVER_SMB
#        define SM_VSERVER_SMB_ENABLED true
#    else
#        define SM_VSERVER_SMB_ENABLED false
#    endif
#    ifdef ENABLE_VSERVER_FTP
#        define SM_VSERVER_FTP_ENABLED true
#    else
#        define SM_VSERVER_FTP_ENABLED false
#    endif
#endif

#ifdef ENABLE_MODEM_LOG
int softmodem_do_log = ENABLE_MODEM_LOG;

static void
sm_log(void *log, const char *fmt, ...)
{
    va_list ap;

    if (softmodem_do_log) {
        va_start(ap, fmt);
        if (log)
            log_out(log, fmt, ap);
        else
            pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define sm_log(log, fmt, ...)
#endif

enum {
    SM_STATE_ON_HOOK = 0,
    SM_STATE_DIAL_TONE,
    SM_STATE_DIALING,
    SM_STATE_RINGBACK,
    SM_STATE_V90_TRAINING,
    SM_STATE_V90_DATA,
    SM_STATE_BUSY,
    SM_STATE_HUNGUP
};

/* Streaming Blackman-windowed sinc rational resampler (out_rate / in_rate = l / m). */
typedef struct sm_resampler_t {
    int      l;
    int      m;
    int      use_table;
    double   wc;
    float    ker[SM_RS_MAX_PHASES][SM_RS_TAPS];
    float    hist[SM_RS_TAPS];
    int      hist_pos;
    int64_t  in_count;
    int64_t  out_count;
} sm_resampler_t;

typedef struct sm_telnet_t {
    bool    binary[2];
    bool    echo[2];
    bool    supressGA[2];
    bool    timingMark[2];
    bool    inIAC;
    bool    recCommand;
    bool    inSub;
    bool    subIAC;
    uint8_t command;
} sm_telnet_t;

struct modem_softmodem_t {
    void              *log;
    softmodem_gpi_cb_t gpi_cb;
    void              *gpi_priv;
    uint16_t           gpi_state;
    uint16_t           gpo_state;

    /* Configuration */
    int                     region;
    int                     law;
    int                     standard;
    bool                    v8bis;
    int                     listen_port;
    int                     telnet_mode;
    int                     connection_type;
    int                     ppp_auth_type;
    int                     mppe_bitmask;
    int                     ppp_compression;
    int                     ccp_mode;
    int                     ccp_direction;
    int                     mppe_key_state_mode;
    int                     mppe_format;
    int                     ipcp_dns_wins_mode;
    int                     ipcp_vj_header_compression;
    int                     ppp_acfc;
    int                     ppp_pfc;
    int                     ppp_numbered_mode;
    int                     ppp_numbered_window;
    int                     ppp_sdp;
    int                     ppp_compound;
    int                     ppp_fcs;
    int                     ppp_lqm;
    int                     ppp_ipv6;
    int                     ppp_callback_delay;
    int                     ppp_keepalive;
    uint32_t                send_deadline_ms;
    char                    username[64];
    char                    password[64];
    uint32_t                ppp_dns1;
    uint32_t                ppp_dns2;
    modem_phonebook_entry_t entries[MODEM_PHONEBOOK_SIZE];
    int                     entries_num;

    /* Call state & telephony DSP */
    int               state;
    bool              off_hook;
    bool              speaker; /* keeping the other modems silent */
    uint32_t          codec_rate;
    modem_line_tone_t line_tone;
    v90m_dtmf_t      *dtmf;
    v90m_callbacks_t  v90m_cbs;
    bool              v90m_active; /* the engine is in a call of ours */
    uint32_t          courier;     /* the port speed, if the guest's modem is a Courier */
    bool              hold;        /* no data goes to the engine */
    char              dial_buf[MODEM_NUMBER_BUFFER_SIZE];
    int               dial_len;
    uint32_t          inter_digit_ms;
    uint32_t          ring_elapsed_ms;
    uint32_t          ring_answer_ms;
    uint32_t          incoming_ring_ms;
    bool              incoming_ringing;

    /* Rate conversion & 20 ms 8 kHz block framing */
    sm_resampler_t rs_down; /* codec_rate -> 8000 Hz */
    sm_resampler_t rs_up;   /* 8000 Hz -> codec_rate */
    int16_t        tx_8k_buf[SM_BLOCK_8K * 2];
    int            tx_8k_count;
    int16_t        rx_codec_ring[SM_RX_RING_SIZE];
    uint32_t       rx_ring_rd;
    uint32_t       rx_ring_wr;
    int16_t        rx_8k_hist[SM_RX_HIST_SIZE]; /* the last received line samples */
    int            rx_8k_hist_pos;

    /* Data layer (shared with serial modem infrastructure) */
    uint8_t            mac[6];
    netcard_t         *card;
    pc_timer_t         tick_timer; /* 1 ms data/network tick */
    bool               is_local_ip;
    bool               data_active;
    bool               closing; /* the far end is gone, but the guest still gets what it had sent */
    uint32_t           closing_ms;
    int                closing_left;
    uint32_t           line_rate; /* of what goes to the guest */
    bool               tcp_connecting;
    bool               tcp_connected;
    uint32_t           tx_stall_ms;
    SOCKET             clientsocket;
    SOCKET             serversocket;
    SOCKET             waitingclientsocket;
    sm_telnet_t        telnet;
    uint8_t            tcp_tx_buf[SM_TCP_TX_BUF_SIZE];
    int                tcp_tx_count;
    uint8_t            early_rx_buf[SM_EARLY_RX_BUF_SIZE]; /* sent by an incoming caller before we answered */
    int                early_rx_count;
    Fifo8              rx_data; /* downstream bytes -> v90modem -> guest */
    uint8_t            slip_tx_buf[0x10000];
    int                slip_tx_count;
    bool               cslip_enabled;
    bool               slip_ppp_warned;
    cslip_ctx_t       *cslip_ctx;
    slip_auth_ctx_t   *slip_auth_ctx;
    bool               ppp_active;
    ppp_ctx_t         *ppp_ctx;
    bool               ras_active;
    modem_ras_decoder_t ras_decoder;
#ifdef ENABLE_VSERVER
    vserver_t         *vserver;
#    ifdef ENABLE_VSERVER_NETBEUI
    nbf_t             *nbf;
#    endif
#    ifdef ENABLE_VSERVER_IPX
    ipx_t             *ipx;
#    endif
#endif
};

/* ---- Helpers ---- */

static int
sm_gcd(int a, int b)
{
    while (b != 0) {
        int t = a % b;
        a     = b;
        b     = t;
    }
    return a ? a : 1;
}

static int16_t
sm_clamp16(float v)
{
    if (v > 32767.0f)
        return 32767;
    if (v < -32768.0f)
        return -32768;
    return (int16_t) lrintf(v);
}

static void
sm_rs_build_kernel(float *dst, double frac, double wc)
{
    double sum = 0.0;

    for (int t = 0; t < SM_RS_TAPS; t++) {
        double x = (double) (t - SM_RS_HALF) - frac;
        double y = wc * x;
        double s = (fabs(y) < 1e-9) ? wc : (wc * sin(M_PI * y) / (M_PI * y));
        double u = (x + (double) SM_RS_HALF + 1.0) / (double) (SM_RS_TAPS + 1);
        double w = 0.42 - 0.5 * cos(2.0 * M_PI * u) + 0.08 * cos(4.0 * M_PI * u);

        dst[t] = (float) (s * w);
        sum += s * w;
    }
    if (sum != 0.0) {
        for (int t = 0; t < SM_RS_TAPS; t++)
            dst[t] = (float) ((double) dst[t] / sum);
    }
}

static void
sm_rs_init(sm_resampler_t *r, int in_rate, int out_rate, double cutoff_hz)
{
    int g;

    memset(r, 0, sizeof(*r));
    if (in_rate <= 0)
        in_rate = SM_LINE_RATE;
    if (out_rate <= 0)
        out_rate = SM_LINE_RATE;

    g        = sm_gcd(in_rate, out_rate);
    r->l     = out_rate / g;
    r->m     = in_rate / g;
    r->wc    = cutoff_hz / ((double) in_rate * 0.5);
    if (r->wc > 1.0)
        r->wc = 1.0;

    if (r->l <= SM_RS_MAX_PHASES) {
        r->use_table = 1;
        for (int p = 0; p < r->l; p++) {
            double frac = (double) (((int64_t) p * r->m) % r->l) / (double) r->l;
            sm_rs_build_kernel(r->ker[p], frac, r->wc);
        }
    } else {
        r->use_table = 0;
    }
}

/* Feed one input sample; write 0..N output samples into out[]. */
static int
sm_rs_push(sm_resampler_t *r, float sample, int16_t *out, int out_cap)
{
    int   produced = 0;
    float tmp_ker[SM_RS_TAPS];

    r->hist[r->hist_pos] = sample;
    r->hist_pos          = (r->hist_pos + 1) % SM_RS_TAPS;
    r->in_count++;

    /* Output k is centered at input index (k * m / l) - HALF, so its rightmost
       tap is at floor(k * m / l). That tap is available once in_count > floor(k * m / l). */
    while (produced < out_cap) {
        int64_t num  = r->out_count * r->m;
        int64_t base = num / r->l;

        if (base >= r->in_count)
            break;

        /* Latest sample in hist is input index (in_count - 1), stored at
           (hist_pos - 1). Tap t (0..SM_RS_TAPS-1) corresponds to input index
           (base - 2*HALF + t), which is at offset (base - 2*HALF + t) - (in_count - 1)
           relative to the latest sample. Since base == in_count - 1 when exact:
           tap 0 is at hist_pos (oldest sample in ring). */
        int          phase = (int) (r->out_count % r->l);
        const float *ker;
        float        acc   = 0.0f;
        int          start;

        if (r->use_table) {
            ker = r->ker[phase];
        } else {
            double frac = (double) (num % r->l) / (double) r->l;
            sm_rs_build_kernel(tmp_ker, frac, r->wc);
            ker = tmp_ker;
        }

        /* Offset from oldest element in ring (which has index in_count - SM_RS_TAPS). */
        start = (int) ((base - (SM_RS_TAPS - 1)) - (r->in_count - SM_RS_TAPS));
        for (int t = 0; t < SM_RS_TAPS; t++) {
            int idx = start + t;
            if (idx >= 0 && idx < SM_RS_TAPS) {
                int ring_idx = (r->hist_pos + idx) % SM_RS_TAPS;
                acc += r->hist[ring_idx] * ker[t];
            }
        }

        out[produced++] = sm_clamp16(acc);
        r->out_count++;
    }

    return produced;
}

static char *
sm_trim(char *str)
{
    size_t len;

    while (*str && isspace((unsigned char) *str))
        str++;
    len = strlen(str);
    while (len > 0 && isspace((unsigned char) str[len - 1]))
        str[--len] = '\0';
    return str;
}

static uint32_t
sm_parse_ipv4(const char *value)
{
    struct in_addr address;

    if (!value || !value[0] || inet_pton(AF_INET, value, &address) != 1)
        return 0;
    return ntohl(address.s_addr);
}

static void
sm_read_phonebook(modem_softmodem_t *sm, const char *path)
{
    char  line[512];
    FILE *file;

    sm->entries_num = 0;
    if (!path || path[0] == '\0')
        return;

    file = plat_fopen(path, "r");
    if (!file)
        return;

    sm_log(sm->log, "Softmodem: Reading phonebook %s\n", path);
    while (fgets(line, sizeof(line), file) != NULL) {
        modem_phonebook_entry_t entry;
        char                   *p;
        char                   *q;

        memset(&entry, 0, sizeof(entry));
        line[strcspn(line, "\r\n")] = '\0';
        p                           = sm_trim(line);
        q                           = &p[strcspn(p, " \t")];
        if (*q == '\0')
            continue;
        *q++ = '\0';
        q    = sm_trim(q);
        q[strcspn(q, " \t")] = '\0';

        snprintf(entry.phone, sizeof(entry.phone), "%s", p);
        snprintf(entry.address, sizeof(entry.address), "%s", q);
        if (entry.phone[0] == '\0' || entry.address[0] == '\0')
            continue;
        if (strspn(entry.phone, "0123456789*=,;#+>ABCDabcd") != strlen(entry.phone))
            continue;

        sm_log(sm->log, "Softmodem: Phonebook %s -> %s\n", entry.phone, entry.address);
        sm->entries[sm->entries_num++] = entry;
        if (sm->entries_num >= MODEM_PHONEBOOK_SIZE)
            break;
    }
    fclose(file);
}

static const char *
sm_lookup_phonebook(modem_softmodem_t *sm, const char *number)
{
    for (int i = 0; i < sm->entries_num; i++) {
        if (strcmp(number, sm->entries[i].phone) == 0)
            return sm->entries[i].address;
    }
    return NULL;
}

static void
sm_update_gpi(modem_softmodem_t *sm, uint16_t gpi)
{
    if (sm->gpi_state != gpi) {
        sm->gpi_state = gpi;
        if (sm->gpi_cb)
            sm->gpi_cb(sm->gpi_priv, gpi);
    }
}

static void
sm_rx_ring_reset(modem_softmodem_t *sm)
{
    int prime;

    sm->rx_ring_rd = 0;
    sm->rx_ring_wr = 0;
    /* Prime 20 ms of silence (one v90modem block) so RX never underruns. */
    prime = (int) ((sm->codec_rate * 20ULL) / 1000ULL);
    if (prime < 160)
        prime = 160;
    if (prime > (SM_RX_RING_SIZE / 2))
        prime = SM_RX_RING_SIZE / 2;
    for (int i = 0; i < prime; i++) {
        sm->rx_codec_ring[sm->rx_ring_wr % SM_RX_RING_SIZE] = 0;
        sm->rx_ring_wr++;
    }
}

static void
sm_rx_ring_push(modem_softmodem_t *sm, const int16_t *samples, int count)
{
    for (int i = 0; i < count; i++) {
        if ((sm->rx_ring_wr - sm->rx_ring_rd) >= SM_RX_RING_SIZE)
            sm->rx_ring_rd++;
        sm->rx_codec_ring[sm->rx_ring_wr % SM_RX_RING_SIZE] = samples[i];
        sm->rx_ring_wr++;
    }
}

static void
sm_init_resamplers(modem_softmodem_t *sm)
{
    int    rate = (sm->codec_rate > 0) ? (int) sm->codec_rate : SM_LINE_RATE;
    double down_cut;

    sm->tx_8k_count = 0;
    if (rate != SM_LINE_RATE) {
        double up_cut;

        /* Keep the whole band: V.34 goes up to 3674 Hz at 3429 baud. */
        down_cut = (rate > SM_LINE_RATE) ? ((double) SM_LINE_RATE * 0.5) : ((double) rate * 0.5);
        sm_rs_init(&sm->rs_down, rate, SM_LINE_RATE, down_cut);
        /* Exact Nyquist-I (wc = 1.0) interpolation when upsampling 8 kHz V.90
           PCM to codec_rate (> 8 kHz) so h(k) = delta[k] (zero inter-symbol
           interference at 8000 sym/s). Anti-alias if codec_rate < 8 kHz. */
        up_cut = (rate > SM_LINE_RATE) ? ((double) SM_LINE_RATE * 0.5) : ((double) rate * 0.45);
        sm_rs_init(&sm->rs_up, SM_LINE_RATE, rate, up_cut);
    }
    sm_rx_ring_reset(sm);
}

/* Drivers change the codec's sample rate in the middle of a call, right after sending the last
   message before a new modulation. Whatever is on its way in either direction must survive that. */
static void
sm_change_rate(modem_softmodem_t *sm, uint32_t rate)
{
    uint32_t old_rate = sm->codec_rate;
    int      pending  = (int) (sm->rx_ring_wr - sm->rx_ring_rd);
    int      tx_count = sm->tx_8k_count;
    int      flushed  = 0;
    int      total;
    int      keep;
    int64_t  target;

    /* Let the samples still inside the transmit filter out to the line. */
    if (old_rate != SM_LINE_RATE) {
        for (int i = 0; i < SM_RS_HALF; i++) {
            int16_t out[4];
            int     n = sm_rs_push(&sm->rs_down, 0.0f, out, 4);

            for (int j = 0; j < n && tx_count < (SM_BLOCK_8K * 2); j++) {
                sm->tx_8k_buf[tx_count++] = out[j];
                flushed++;
            }
        }
    }

    sm->codec_rate = rate;
    sm_init_resamplers(sm);

    /* Those samples came early, so the new filter starts as many samples later. */
    sm->tx_8k_count = tx_count;
    if (rate != SM_LINE_RATE)
        sm->rs_down.out_count = flushed;

    /* Convert what the codec has not received yet again, now to the new rate. There must be
       no less of it than before, or the codec would run out ahead of the next block. */
    target = ((int64_t) pending * SM_LINE_RATE) / old_rate;
    if (rate == SM_LINE_RATE)
        target += SM_RS_HALF; /* what was still inside the receive filter */
    keep = (int) ((target * rate) / SM_LINE_RATE);
    if (keep > SM_RX_RING_SIZE)
        keep = SM_RX_RING_SIZE;

    sm->rx_ring_rd = sm->rx_ring_wr = 0;
    total          = 0;
    for (int i = 0; i < SM_RX_HIST_SIZE; i++) {
        int16_t sample = sm->rx_8k_hist[(sm->rx_8k_hist_pos + i) % SM_RX_HIST_SIZE];

        if (rate == SM_LINE_RATE) {
            sm_rx_ring_push(sm, &sample, 1);
            total++;
        } else {
            int16_t out[4];
            int     n = sm_rs_push(&sm->rs_up, (float) sample, out, 4);

            sm_rx_ring_push(sm, out, n);
            total += n;
        }
    }
    if (keep < total)
        sm->rx_ring_rd = sm->rx_ring_wr - keep;
}

/* ---- Data layer (PPP / SLIP / CSLIP / RAS / TCP + Telnet) ---- */

static void
sm_fifo8_grow(Fifo8 *fifo)
{
    uint32_t size = fifo->capacity * 2;
    uint32_t used = fifo8_num_used(fifo);
    uint8_t *temp = (uint8_t *) calloc(size, 1);

    if (!temp)
        fatal("Softmodem: Out of memory growing FIFO\n");

    for (uint32_t pos = 0; pos < used; pos++)
        temp[pos] = fifo8_pop(fifo);

    fifo8_destroy(fifo);
    fifo8_create(fifo, size);
    fifo8_push_all(fifo, temp, used);
    free(temp);
}

static void
sm_push_downstream(void *priv, const uint8_t *data, int len)
{
    modem_softmodem_t *sm = (modem_softmodem_t *) priv;

    if (!sm || !data || len <= 0)
        return;
    while (len >= (int) fifo8_num_free(&sm->rx_data))
        sm_fifo8_grow(&sm->rx_data);
    fifo8_push_all(&sm->rx_data, (uint8_t *) data, (uint32_t) len);
}

#ifdef ENABLE_VSERVER
static void
sm_vserver_output(void *priv, const uint8_t *ip_pkt, int len)
{
    modem_softmodem_t *sm = (modem_softmodem_t *) priv;

    if (sm->ppp_active && sm->ppp_ctx)
        ppp_wrap_ip(sm->ppp_ctx, ip_pkt, len);
}
#endif

static void
sm_ppp_send_ip(void *priv, const uint8_t *ip_pkt, int len)
{
    modem_softmodem_t *sm = (modem_softmodem_t *) priv;
    uint8_t           *buf;

    if (!sm->card)
        return;

    buf = (uint8_t *) calloc((size_t) len + 14, 1);
    if (!buf)
        return;

#ifdef ENABLE_VSERVER
    if (sm->vserver && vserver_process_ipv4(sm->vserver, ip_pkt, len)) {
        free(buf);
        return;
    }
#endif

    memset(buf, 0xff, 6);
    memset(buf + 6, 0xfc, 6);
    buf[12] = 0x08;
    buf[13] = 0x00;
    memcpy(buf + 14, ip_pkt, (size_t) len);
    network_tx(sm->card, buf, len + 14);
    free(buf);
}

static void
sm_ppp_send_ip6(void *priv, const uint8_t *ip_pkt, int len)
{
    modem_softmodem_t *sm  = (modem_softmodem_t *) priv;
    uint8_t           *buf;

    if (!sm->card || !ip_pkt || len < 40)
        return;
    buf = (uint8_t *) calloc((size_t) len + 14, 1);
    if (!buf)
        return;

    memset(buf, 0xff, 6);
    memset(buf + 6, 0xfc, 6);
    buf[12] = 0x86;
    buf[13] = 0xdd;
    memcpy(buf + 14, ip_pkt, (size_t) len);
    network_tx(sm->card, buf, len + 14);
    free(buf);
}

#ifdef ENABLE_VSERVER_NETBEUI
static void
sm_ppp_send_nbf(void *priv, const uint8_t *frame, int len)
{
    modem_softmodem_t *sm = (modem_softmodem_t *) priv;

    if (!sm->nbf)
        return;
    nbf_set_max_frame(sm->nbf, ppp_nbf_max_frame(sm->ppp_ctx));
    nbf_input(sm->nbf, frame, len);
}

static void
sm_ras_send_nbf(void *priv, uint8_t address, const uint8_t *frame, size_t length)
{
    modem_softmodem_t *sm = (modem_softmodem_t *) priv;

    (void) address;
    if (!sm->nbf || length > MODEM_RAS_MAX_PAYLOAD || length < 3)
        return;
    nbf_set_max_frame(sm->nbf, MODEM_RAS_MAX_PAYLOAD);
    nbf_input(sm->nbf, frame, (int) length);
}

static void
sm_nbf_output(void *priv, const uint8_t *frame, int len)
{
    modem_softmodem_t *sm = (modem_softmodem_t *) priv;

    if (sm->ppp_ctx)
        ppp_wrap_nbf(sm->ppp_ctx, frame, len);
    else if (sm->ras_active)
        modem_ras_send_nbf(sm_push_downstream, sm, frame, len);
}
#endif

#ifdef ENABLE_VSERVER_IPX
static void
sm_ppp_send_ipx(void *priv, const uint8_t *packet, int len)
{
    modem_softmodem_t *sm = (modem_softmodem_t *) priv;

    if (!sm->ipx)
        return;
    ipx_configure(sm->ipx, ppp_ipx_network(sm->ppp_ctx), ppp_ipx_node(sm->ppp_ctx),
                  ppp_ipx_max_packet(sm->ppp_ctx));
    ipx_input(sm->ipx, packet, len);
}

static void
sm_ipx_output(void *priv, const uint8_t *packet, int len)
{
    modem_softmodem_t *sm = (modem_softmodem_t *) priv;

    if (sm->ppp_ctx)
        ppp_wrap_ipx(sm->ppp_ctx, packet, len);
}
#endif

static void
sm_slip_tx_packet(modem_softmodem_t *sm, uint8_t *p, uint32_t len)
{
    uint8_t *decoded = (uint8_t *) calloc(len, 1);
    size_t   received;

    if (!decoded)
        return;

    if (!slip_decode_frame_logged(sm->log, p, len, decoded, len, &received) || received == 0) {
        free(decoded);
        return;
    }

    if (!sm->slip_ppp_warned && slip_packet_looks_like_ppp(decoded, received)) {
        sm->slip_ppp_warned = true;
        sm_log(sm->log, "Softmodem SLIP: guest is sending PPP frames while connection type is SLIP\n");
    }

    {
        uint8_t *ip_data    = decoded;
        int      ip_len     = (int) received;
        uint8_t *decomp_buf = NULL;
        uint8_t *eth_buf;

        if (sm->cslip_enabled && sm->cslip_ctx) {
            decomp_buf = (uint8_t *) calloc((size_t) ip_len + VJ_MAX_HDR, 1);
            if (!decomp_buf) {
                free(decoded);
                return;
            }
            ip_len = cslip_decompress_packet(sm->cslip_ctx, ip_data, ip_len, decomp_buf);
            if (ip_len <= 0) {
                free(decomp_buf);
                free(decoded);
                return;
            }
            ip_data = decomp_buf;
        }

        if (sm->card) {
            eth_buf = (uint8_t *) calloc((size_t) ip_len + 14, 1);
            if (eth_buf) {
                memset(eth_buf, 0xff, 6);
                memset(eth_buf + 6, 0xfc, 6);
                eth_buf[12] = 0x08;
                eth_buf[13] = 0x00;
                memcpy(eth_buf + 14, ip_data, (size_t) ip_len);
                network_tx(sm->card, eth_buf, ip_len + 14);
                free(eth_buf);
            }
        }
        if (decomp_buf)
            free(decomp_buf);
    }
    free(decoded);
}

static void
sm_tcp_enqueue_tx(modem_softmodem_t *sm, uint8_t byte)
{
    if (sm->tcp_tx_count < SM_TCP_TX_BUF_SIZE)
        sm->tcp_tx_buf[sm->tcp_tx_count++] = byte;
}

static void
sm_process_telnet(modem_softmodem_t *sm, const uint8_t *data, int size)
{
    for (int i = 0; i < size; i++) {
        uint8_t c = data[i];

        if (sm->telnet.inSub) { /* what the server says about an option, up to IAC SE */
            if (sm->telnet.subIAC && (c == 240))
                sm->telnet.inSub = false;
            sm->telnet.subIAC = !sm->telnet.subIAC && (c == 255);
            continue;
        }
        if (sm->telnet.inIAC) {
            if (sm->telnet.recCommand) {
                if ((c != 0) && (c != 1) && (c != 3)) {
                    if (sm->telnet.command == 251 || sm->telnet.command == 252) {
                        sm_tcp_enqueue_tx(sm, 0xff);
                        sm_tcp_enqueue_tx(sm, 254);
                        sm_tcp_enqueue_tx(sm, c);
                    } else if (sm->telnet.command == 253 || sm->telnet.command == 254) {
                        sm_tcp_enqueue_tx(sm, 0xff);
                        sm_tcp_enqueue_tx(sm, 252);
                        sm_tcp_enqueue_tx(sm, c);
                    }
                }
                switch (sm->telnet.command) {
                    case 251: /* WILL */
                        if (c == 0) sm->telnet.binary[TEL_SERVER] = true;
                        if (c == 1) sm->telnet.echo[TEL_SERVER] = true;
                        if (c == 3) sm->telnet.supressGA[TEL_SERVER] = true;
                        break;
                    case 252: /* WONT */
                        if (c == 0) sm->telnet.binary[TEL_SERVER] = false;
                        if (c == 1) sm->telnet.echo[TEL_SERVER] = false;
                        if (c == 3) sm->telnet.supressGA[TEL_SERVER] = false;
                        break;
                    case 253: /* DO */
                        if (c == 0) {
                            sm->telnet.binary[TEL_CLIENT] = true;
                            sm_tcp_enqueue_tx(sm, 0xff);
                            sm_tcp_enqueue_tx(sm, 251);
                            sm_tcp_enqueue_tx(sm, 0);
                        } else if (c == 1) {
                            sm->telnet.echo[TEL_CLIENT] = false;
                            sm_tcp_enqueue_tx(sm, 0xff);
                            sm_tcp_enqueue_tx(sm, 252);
                            sm_tcp_enqueue_tx(sm, 1);
                        } else if (c == 3) {
                            sm->telnet.supressGA[TEL_CLIENT] = true;
                            sm_tcp_enqueue_tx(sm, 0xff);
                            sm_tcp_enqueue_tx(sm, 251);
                            sm_tcp_enqueue_tx(sm, 3);
                        }
                        break;
                    case 254: /* DONT */
                        if (c == 0) {
                            sm->telnet.binary[TEL_CLIENT] = false;
                            sm_tcp_enqueue_tx(sm, 0xff);
                            sm_tcp_enqueue_tx(sm, 252);
                            sm_tcp_enqueue_tx(sm, 0);
                        } else if (c == 1) {
                            sm->telnet.echo[TEL_CLIENT] = false;
                            sm_tcp_enqueue_tx(sm, 0xff);
                            sm_tcp_enqueue_tx(sm, 252);
                            sm_tcp_enqueue_tx(sm, 1);
                        } else if (c == 3) {
                            sm->telnet.supressGA[TEL_CLIENT] = false;
                            sm_tcp_enqueue_tx(sm, 0xff);
                            sm_tcp_enqueue_tx(sm, 252);
                            sm_tcp_enqueue_tx(sm, 3);
                        }
                        break;
                    default:
                        break;
                }
                sm->telnet.inIAC      = false;
                sm->telnet.recCommand = false;
                continue;
            } else {
                if (c == 249) {
                    sm->telnet.inIAC = false;
                    continue;
                }
                if (c == 250) {
                    sm->telnet.inIAC  = false;
                    sm->telnet.inSub  = true;
                    sm->telnet.subIAC = false;
                    continue;
                }
                if (c == 251 || c == 252 || c == 253 || c == 254) {
                    sm->telnet.command    = c;
                    sm->telnet.recCommand = true;
                    continue;
                }
                if (c == 255) {
                    sm_push_downstream(sm, &c, 1);
                    sm->telnet.inIAC = false;
                    continue;
                }
                sm->telnet.inIAC = false;
                continue;
            }
        } else {
            if (c == 255) {
                sm->telnet.inIAC = true;
                continue;
            }
            sm_push_downstream(sm, &c, 1);
        }
    }
}

static void
sm_end_v90_call(modem_softmodem_t *sm)
{
    if (sm->v90m_active)
        v90m_end_call();
    sm->v90m_active = false;
}

static void
sm_teardown_data(modem_softmodem_t *sm)
{
    sm->data_active    = false;
    sm->closing        = false;
    sm->tcp_connecting = false;
    sm->tcp_connected  = false;
    sm->tx_stall_ms    = 0;
    sm->tcp_tx_count   = 0;
    sm->slip_tx_count  = 0;
    sm->early_rx_count = 0;

    if (sm->ppp_ctx) {
        ppp_close(sm->ppp_ctx);
        sm->ppp_ctx = NULL;
    }
    sm->ppp_active = false;
    sm->ras_active = false;
    modem_ras_decoder_init(&sm->ras_decoder, NULL, NULL, NULL);

    if (sm->slip_auth_ctx) {
        slip_auth_close(sm->slip_auth_ctx);
        sm->slip_auth_ctx = NULL;
    }

    if (sm->clientsocket != (SOCKET) -1) {
        plat_netsocket_close(sm->clientsocket);
        sm->clientsocket = (SOCKET) -1;
    }

    fifo8_reset(&sm->rx_data);
    memset(&sm->telnet, 0, sizeof(sm->telnet));
}

#define SM_CLOSING_WINDOW_BITS 15360 /* what error control can have on its way: 15 frames of 128 bytes */
#define SM_CLOSING_STALL_MS    10000

/* The far end has ended the call. Nothing more goes to or comes from it. */
static void
sm_hangup_after_data(modem_softmodem_t *sm)
{
    if (sm->closing)
        return;

    if (sm->ppp_ctx) {
        ppp_close(sm->ppp_ctx);
        sm->ppp_ctx = NULL;
    }
    sm->ppp_active = false;
    if (sm->clientsocket != (SOCKET) -1) {
        plat_netsocket_close(sm->clientsocket);
        sm->clientsocket = (SOCKET) -1;
    }
    sm->tcp_tx_count = 0;
    sm->closing      = true;
    sm->closing_ms   = 0;
    sm->closing_left = -1;
}

static void
sm_closing_tick(modem_softmodem_t *sm)
{
    int      left = (int) fifo8_num_used(&sm->rx_data) + v90m_put_used();
    uint32_t wait = SM_CLOSING_STALL_MS; /* for a guest that takes no more */

    if (left == 0)
        wait = 1000 + SM_CLOSING_WINDOW_BITS * 1000 / (sm->line_rate ? sm->line_rate : 2400);
    if (left != sm->closing_left) {
        sm->closing_left = left;
        sm->closing_ms   = 0;
    } else if (++sm->closing_ms >= wait) {
        sm_log(sm->log, "Softmodem: %d bytes were not delivered -> hangup\n", left);
        sm_end_v90_call(sm);
        sm_teardown_data(sm);
        if (sm->off_hook)
            sm->state = SM_STATE_HUNGUP;
    }
}

static int sm_network_rx(void *priv, uint8_t *buf, int io_len);

static void
sm_start_data_layer(modem_softmodem_t *sm)
{
    fifo8_reset(&sm->rx_data);
    sm->tcp_tx_count  = 0;
    sm->slip_tx_count = 0;
    sm->tx_stall_ms   = 0;
    memset(&sm->telnet, 0, sizeof(sm->telnet));

    if (!sm->is_local_ip) {
        sm->data_active = (sm->clientsocket != (SOCKET) -1);
        return;
    }

    /* Attach SLiRP lazily so softmodem_init() (during sound_card_reset())
     * runs before network_reset() without colliding with NIC #1's 10.0.2.0/24
     * subnet allocation. */
    if (!sm->card)
        sm->card = network_attach_modem(sm, sm->mac, sm_network_rx);

    sm->data_active = true;

    if (sm->connection_type == MODEM_TYPE_RAS) {
#ifdef ENABLE_VSERVER_NETBEUI
        if (!sm->nbf)
            sm->nbf = nbf_init(sm->log, sm_nbf_output, sm);
        if (!sm->nbf || !nbf_set_ras_credentials(sm->nbf, sm->username, sm->password)) {
            sm_log(sm->log, "Softmodem: RAS initialization failed\n");
            sm->data_active = false;
            return;
        }
        nbf_reset(sm->nbf);
        modem_ras_decoder_init(&sm->ras_decoder, sm_ras_send_nbf, NULL, sm);
        sm->ras_active = true;
#else
        sm_log(sm->log, "Softmodem: RAS requires NetBEUI support\n");
        sm->data_active = false;
#endif
        return;
    }

    if (sm->connection_type == MODEM_TYPE_PPP) {
        sm->ppp_ctx = ppp_init(sm, sm->log, sm_push_downstream, sm_ppp_send_ip);
        if (!sm->ppp_ctx) {
            sm_log(sm->log, "Softmodem: PPP initialization failed\n");
            sm->data_active = false;
            return;
        }
        sm->ppp_active = true;

        if (sm->card && sm->card->slirp_host_ip) {
            sm->ppp_ctx->our_ip  = sm->card->slirp_host_ip;
            sm->ppp_ctx->peer_ip = sm->card->slirp_dhcp_ip;
            sm->ppp_ctx->dns1    = sm->card->slirp_dns_ip;
            sm->ppp_ctx->dns2    = sm->card->slirp_dns_ip;
        }

        ppp_multilink_configure(sm->ppp_ctx, NULL);
        sm->ppp_ctx->multilink_auto      = true;
        sm->ppp_ctx->auth_type           = ppp_auth_type_from_config(sm->ppp_auth_type);
        sm->ppp_ctx->auth_auto           = (sm->ppp_auth_type == PPP_AUTH_CONFIG_AUTOMATIC);
        ppp_mppe_set_policy(sm->ppp_ctx, (uint32_t) sm->mppe_bitmask, (uint8_t) sm->mppe_format);
        sm->ppp_ctx->ppp_compression     = (uint8_t) sm->ppp_compression;
        sm->ppp_ctx->ccp_mode            = (uint8_t) sm->ccp_mode;
        sm->ppp_ctx->ccp_direction       = (uint8_t) sm->ccp_direction;
        sm->ppp_ctx->mppe_key_state_mode = (uint8_t) sm->mppe_key_state_mode;
        sm->ppp_ctx->mppe_format         = (uint8_t) sm->mppe_format;
        sm->ppp_ctx->ppp_keepalive_s     = (uint16_t) sm->ppp_keepalive;
        sm->ppp_ctx->ppp_numbered_mode   = (uint8_t) sm->ppp_numbered_mode;
        sm->ppp_ctx->ppp_numbered_window = (uint8_t) sm->ppp_numbered_window;
        sm->ppp_ctx->ppp_sdp_mode        = (uint8_t) sm->ppp_sdp;
        sm->ppp_ctx->ppp_compound_mode   = (uint8_t) sm->ppp_compound;
        sm->ppp_ctx->ppp_fcs_mode        = (uint8_t) sm->ppp_fcs;
        sm->ppp_ctx->ppp_lqm_mode        = (uint8_t) sm->ppp_lqm;
        sm->ppp_ctx->ppp_ipv6_mode       = (uint8_t) sm->ppp_ipv6;
        sm->ppp_ctx->network_send_ip6    = sm_ppp_send_ip6;
        sm->ppp_ctx->ppp_callback_mode   = PPP_CALLBACK_DISABLED;
        sm->ppp_ctx->ppp_acfc_mode       = (uint8_t) sm->ppp_acfc;
        sm->ppp_ctx->ppp_pfc_mode        = (uint8_t) sm->ppp_pfc;
        sm->ppp_ctx->request_acfc        = (sm->ppp_acfc != 0);
        sm->ppp_ctx->request_pfc         = (sm->ppp_pfc != 0);
        sm->ppp_ctx->ipcp_vj_mode        = (uint8_t) sm->ipcp_vj_header_compression;
        sm->ppp_ctx->ipcp_vj_request     = (sm->ipcp_vj_header_compression != 0);
        sm->ppp_ctx->ipcp_dns_wins_mode  = (uint8_t) sm->ipcp_dns_wins_mode;
        memcpy(sm->ppp_ctx->username, sm->username, sizeof(sm->ppp_ctx->username));
        memcpy(sm->ppp_ctx->password, sm->password, sizeof(sm->ppp_ctx->password));

#ifdef ENABLE_VSERVER_NETBEUI
        if (!sm->nbf)
            sm->nbf = nbf_init(sm->log, sm_nbf_output, sm);
        if (sm->nbf) {
            nbf_reset(sm->nbf);
            sm->ppp_ctx->network_send_nbf = sm_ppp_send_nbf;
        }
#endif
#ifdef ENABLE_VSERVER_IPX
        if (!sm->ipx) {
            static const uint8_t unassigned[IPX_NODE_LENGTH] = { 0 };
            sm->ipx = ipx_init(sm->log, unassigned, sm_ipx_output, sm);
        }
        if (sm->ipx) {
            ipx_reset(sm->ipx);
            sm->ppp_ctx->network_send_ipx = sm_ppp_send_ipx;
        }
#endif
#ifdef ENABLE_VSERVER
        if (sm->card && sm->card->slirp_host_ip) {
            uint32_t wins_ip = (sm->card->slirp_host_ip & 0xffffff00u) | VSERVER_SLIRP_HOST_ID;
            if (!sm->vserver) {
                sm->vserver = vserver_init(sm->log, wins_ip, SM_VSERVER_WINS_ENABLED,
                                           SM_VSERVER_SMB_ENABLED, SM_VSERVER_FTP_ENABLED,
                                           sm_vserver_output, sm);
#    ifdef ENABLE_VSERVER_PPTP
                if (sm->vserver)
                    pptp_attach(sm->vserver, sm->log, SM_PPTP_NETBEUI, SM_PPTP_IPX);
#    endif
            }
#    ifdef ENABLE_VSERVER_WINS
            if (sm->vserver)
                sm->ppp_ctx->wins1 = wins_ip;
#    endif
        }
#endif

        if (sm->ppp_dns1)
            sm->ppp_ctx->dns1 = sm->ppp_dns1;
        if (sm->ppp_dns2)
            sm->ppp_ctx->dns2 = sm->ppp_dns2;

        ppp_start(sm->ppp_ctx);
        if (sm->ppp_ctx->state == PPP_STATE_DEAD) {
            sm_log(sm->log, "Softmodem: PPP startup failed\n");
            sm_teardown_data(sm);
        }
    } else {
        /* SLIP or CSLIP */
        sm->cslip_enabled   = (sm->connection_type == MODEM_TYPE_CSLIP);
        sm->slip_ppp_warned = false;
        if (sm->username[0]) {
            sm->slip_auth_ctx = slip_auth_init(sm, sm->log, sm_push_downstream,
                                               sm->username, sm->password);
            if (!sm->slip_auth_ctx) {
                sm_teardown_data(sm);
                return;
            }
            slip_auth_start(sm->slip_auth_ctx);
        }
    }
}

static void
sm_handle_upstream_byte(modem_softmodem_t *sm, uint8_t data)
{
    if (!sm->data_active || sm->closing)
        return;

    if (sm->is_local_ip) {
        if (sm->slip_auth_ctx && sm->slip_auth_ctx->ignore_lf) {
            if (data == '\n') {
                slip_auth_rx_byte(sm->slip_auth_ctx, data);
                return;
            }
            sm->slip_auth_ctx->ignore_lf = false;
        }
        if (sm->slip_auth_ctx && sm->slip_auth_ctx->active) {
            if (slip_auth_rx_byte(sm->slip_auth_ctx, data)) {
                if (sm->slip_auth_ctx->state != SLIP_AUTH_DONE_OK) {
                    sm_log(sm->log, "Softmodem: SLIP auth failed\n");
                    sm_hangup_after_data(sm);
                }
            }
            return;
        }
        if (sm->ppp_active && sm->ppp_ctx) {
            ppp_rx_byte(sm->ppp_ctx, data);
            if (sm->ppp_ctx->state == PPP_STATE_DEAD) {
                sm_log(sm->log, "Softmodem: PPP link closed\n");
                sm_hangup_after_data(sm);
            }
            return;
        }
        if (sm->ras_active) {
            modem_ras_rx_byte(&sm->ras_decoder, data);
            return;
        }
        if (sm->slip_tx_count < (int) sizeof(sm->slip_tx_buf)) {
            sm->slip_tx_buf[sm->slip_tx_count++] = data;
            if (data == SLIP_END) {
                sm_slip_tx_packet(sm, sm->slip_tx_buf, (uint32_t) sm->slip_tx_count);
                sm->slip_tx_count = 0;
            }
        } else if (data == SLIP_END) { /* that was too long for a packet */
            sm->slip_tx_count = 0;
        }
    } else {
        if (sm->telnet_mode && (data == 0xff))
            sm_tcp_enqueue_tx(sm, 0xff);
        sm_tcp_enqueue_tx(sm, data);
    }
}

/* Network packet arriving from SLiRP -> PPP/SLIP/CSLIP -> rx_data FIFO. */
static int
sm_network_rx(void *priv, uint8_t *buf, int io_len)
{
    modem_softmodem_t *sm = (modem_softmodem_t *) priv;

    if (!buf || io_len < 14)
        return 1;
    if (!sm->data_active || !sm->is_local_ip || sm->closing)
        return 1;
    if (sm->slip_auth_ctx && sm->slip_auth_ctx->active)
        return 1;

    if (sm->ppp_active && sm->ppp_ctx) {
        if (buf[12] == 0x86 && buf[13] == 0xdd && sm->ppp_ctx->ppp_ipv6_mode != PPP_IPV6_DISABLED) {
            if (!ppp_ipv6_ready(sm->ppp_ctx) || io_len < 54)
                return 1;
            if (fifo8_num_used(&sm->rx_data) >= SM_RX_BACKPRESSURE)
                return 0;
            ppp_wrap_ip6(sm->ppp_ctx, buf + 14, io_len - 14);
            return 1;
        }
        if (!(buf[12] == 0x08 && buf[13] == 0x00))
            return 1;
        if (fifo8_num_used(&sm->rx_data) >= SM_RX_BACKPRESSURE)
            return 0;
        ppp_wrap_ip(sm->ppp_ctx, buf + 14, io_len - 14);
        return 1;
    }

    if (sm->ras_active)
        return 1;

    /* SLIP / CSLIP */
    if (!(buf[12] == 0x08 && buf[13] == 0x00))
        return 1;
    if (fifo8_num_used(&sm->rx_data) >= SM_RX_BACKPRESSURE)
        return 0;

    {
        uint8_t *ip_data  = buf + 14;
        int      ip_len   = io_len - 14;
        uint8_t *comp_buf = NULL;
        uint8_t *encoded;
        size_t   encoded_len = 0;

        if (sm->cslip_enabled && sm->cslip_ctx) {
            int type = VJ_TYPE_IP;
            comp_buf = (uint8_t *) calloc((size_t) ip_len + VJ_MAX_HDR, 1);
            if (comp_buf) {
                int clen = cslip_compress_logged(sm->cslip_ctx, ip_data, ip_len, comp_buf, &type);
                if (clen > 0) {
                    ip_data = comp_buf;
                    ip_len  = clen;
                    if (type == VJ_TYPE_COMPRESSED_TCP)
                        ip_data[0] |= VJ_TYPE_COMPRESSED_TCP;
                    else if (type == VJ_TYPE_UNCOMPRESSED_TCP)
                        ip_data[0] |= VJ_UNCOMPRESSED_MARKER;
                }
            }
        }

        encoded = (uint8_t *) calloc((size_t) ip_len * 2 + 4, 1);
        if (encoded) {
            if (slip_encode_frame_logged(sm->log, ip_data, (size_t) ip_len,
                                         encoded, (size_t) ip_len * 2 + 4, &encoded_len)) {
                sm_push_downstream(sm, encoded, (int) encoded_len);
            }
            free(encoded);
        }
        if (comp_buf)
            free(comp_buf);
    }
    return 1;
}

/* ---- v90modem callbacks ---- */

static void
sm_v90_on_rx_data(void *priv, const uint8_t *data, int len)
{
    modem_softmodem_t *sm = (modem_softmodem_t *) priv;

    for (int i = 0; i < len; i++)
        sm_handle_upstream_byte(sm, data[i]);
}

static void
sm_v90_on_connected(void *priv, int rate, int tx_rate, int rx_rate, const char *carrier)
{
    modem_softmodem_t *sm = (modem_softmodem_t *) priv;

    pclog("Softmodem: CONNECT %d (%s, down %d / up %d)\n",
          tx_rate ? tx_rate : rate, (carrier && carrier[0]) ? carrier : "unknown", tx_rate, rx_rate);
    sm->state     = SM_STATE_V90_DATA;
    sm->line_rate = (uint32_t) (tx_rate ? tx_rate : rate);
    sm_start_data_layer(sm);
}

static void
sm_v90_on_disconnected(void *priv, const char *cause)
{
    modem_softmodem_t *sm = (modem_softmodem_t *) priv;

    sm_log(sm->log, "Softmodem: v90modem disconnected (%s)\n", cause ? cause : "");
    sm_teardown_data(sm);
    if (sm->off_hook)
        sm->state = SM_STATE_HUNGUP;
}

/* ---- DTMF & Call Control ---- */

static void
sm_dtmf_callback(void *priv, const char *digits, int len)
{
    modem_softmodem_t *sm = (modem_softmodem_t *) priv;

    for (int i = 0; i < len; i++) {
        if (sm->dial_len < (int) sizeof(sm->dial_buf) - 1) {
            sm->dial_buf[sm->dial_len++] = digits[i];
            sm->dial_buf[sm->dial_len]   = '\0';
        }
    }
    sm->inter_digit_ms = 0;
    if (sm->state == SM_STATE_DIAL_TONE) {
        modem_line_tone_set_state(&sm->line_tone, MODEM_LINE_TONE_SILENCE);
        sm->state = SM_STATE_DIALING;
    }
    sm_log(sm->log, "Softmodem: DTMF '%.*s' (number so far: '%s')\n", len, digits, sm->dial_buf);
}

static const char *
sm_standard_mode(int standard)
{
    switch (standard) {
        case MODEM_SOUND_STD_V21:     return "v21";
        case MODEM_SOUND_STD_V22:     return "v22-1200";
        case MODEM_SOUND_STD_V22BIS:  return "v22";
        case MODEM_SOUND_STD_V32:     return "v32";
        case MODEM_SOUND_STD_V32BIS:  return "v32bis";
        case MODEM_SOUND_STD_V34:     return "v34";
        case MODEM_SOUND_STD_K56FLEX: return "k56";
        case MODEM_SOUND_STD_X2:      return "x2";
        case MODEM_SOUND_STD_V90:     return "v90";
        case MODEM_SOUND_STD_V92:
        default:                      return "v92";
    }
}

static void
sm_start_v90_call(modem_softmodem_t *sm, bool originate)
{
    const char *mode = sm_standard_mode(sm->standard);

    if (sm->courier) {
        /* It goes no faster than its port, and so does not use the PCM standards on a slow
           one. Called with V.90 it still falls back to V.34, but with x2 only after a wait.
           And v90modem cannot call it with x2. */
        bool pcm = sm->courier >= 38400;

        if (sm->standard > MODEM_SOUND_STD_V34 && (originate ? (!pcm || sm->standard < MODEM_SOUND_STD_V90)
                                                             : (!pcm && sm->standard == MODEM_SOUND_STD_X2)))
            mode = sm_standard_mode(MODEM_SOUND_STD_V34);
    } else if (originate) {
        /* A caller to a modem on an analog line has one as well, which leaves V.34 as
           the fastest standard, as the PCM ones need a digital end. This matters, as
           C-Media's PCTel driver never gets data through if it answers a V.90 call. */
        switch (sm->standard) {
            case MODEM_SOUND_STD_K56FLEX:
            case MODEM_SOUND_STD_X2:
            case MODEM_SOUND_STD_V90:
            case MODEM_SOUND_STD_V92:
                mode = sm_standard_mode(MODEM_SOUND_STD_V34);
                break;

            default:
                break;
        }
    }

    if (!v90m_claim(&sm->v90m_cbs)) {
        pclog("Softmodem: Another modem is using v90modem -> BUSY\n");
        sm_teardown_data(sm);
        sm->state = SM_STATE_BUSY;
        modem_line_tone_set_state(&sm->line_tone, MODEM_LINE_TONE_BUSY);
        return;
    }
    sm->v90m_active = true;

    modem_line_tone_set_state(&sm->line_tone, MODEM_LINE_TONE_SILENCE);
    sm->state = SM_STATE_V90_TRAINING;
    sm->law   = modem_sound_region_law(sm->region);
    pclog("Softmodem: %s with v90modem (%s, mode=%s, V.8bis %s)\n",
          originate ? "Calling" : "Answering call",
          sm->law == V90M_LAW_ALAW ? "A-law" : "u-law",
          mode,
          sm->v8bis ? "on" : "off");
    v90m_set_v8bis(sm->v8bis);
    v90m_start_call(sm->law, mode, originate);
}

static void
sm_resolve_and_dial(modem_softmodem_t *sm)
{
    const char *mapped;
    char        target[MODEM_NUMBER_BUFFER_SIZE];
    char        host[MODEM_NUMBER_BUFFER_SIZE];
    uint16_t    port = 23;
    char       *colon;

    target[0] = '\0';
    mapped    = sm_lookup_phonebook(sm, sm->dial_buf);
    if (mapped) {
        snprintf(target, sizeof(target), "%s", mapped);
    } else if (!strcmp(sm->dial_buf, "0000") || !strcmp(sm->dial_buf, "000000000000")) {
        snprintf(target, sizeof(target), "0.0.0.0");
    } else if (strlen(sm->dial_buf) >= 12 && strspn(sm->dial_buf, "0123456789") == strlen(sm->dial_buf)) {
        /* 12-digit IP + optional port (same transformation as char_modem.c). */
        int    o[4];
        size_t fl = strlen(sm->dial_buf);
        int    ok = 1;

        for (int idx = 0; idx < 4; idx++) {
            o[idx] = (sm->dial_buf[idx * 3] - '0') * 100 +
                     (sm->dial_buf[idx * 3 + 1] - '0') * 10 +
                     (sm->dial_buf[idx * 3 + 2] - '0');
            if (o[idx] > 255)
                ok = 0;
        }
        if (ok) {
            if (fl > 12)
                snprintf(target, sizeof(target), "%d.%d.%d.%d:%.16s",
                         o[0], o[1], o[2], o[3], &sm->dial_buf[12]);
            else
                snprintf(target, sizeof(target), "%d.%d.%d.%d",
                         o[0], o[1], o[2], o[3]);
        }
    }

    if (target[0] == '\0') {
        pclog("Softmodem: Dialed '%s' (no route) -> BUSY\n", sm->dial_buf);
        sm->state = SM_STATE_BUSY;
        modem_line_tone_set_state(&sm->line_tone, MODEM_LINE_TONE_BUSY);
        return;
    }

    if (!strcmp(target, "0.0.0.0") || !strcmp(target, "0000") || !strcmp(target, "000000000000")) {
        pclog("Softmodem: Dialed '%s' -> local IP (%d)\n", sm->dial_buf, sm->connection_type);
        sm->is_local_ip     = true;
        sm->ring_elapsed_ms = 0;
        sm->ring_answer_ms  = 2600;
        sm->state           = SM_STATE_RINGBACK;
        modem_line_tone_set_state(&sm->line_tone, MODEM_LINE_TONE_RINGBACK);
        return;
    }

    snprintf(host, sizeof(host), "%s", target);
    colon = strrchr(host, ':');
    if (colon) {
        *colon++ = '\0';
        port     = (uint16_t) atoi(colon);
        if (port == 0)
            port = 23;
    }

    pclog("Softmodem: Dialed '%s' -> TCP %s:%u\n", sm->dial_buf, host, (unsigned) port);
    sm->is_local_ip  = false;
    sm->clientsocket = plat_netsocket_create(NET_SOCKET_TCP);
    if (sm->clientsocket == (SOCKET) -1 || plat_netsocket_connect(sm->clientsocket, host, port) == -1) {
        if (sm->clientsocket != (SOCKET) -1) {
            plat_netsocket_close(sm->clientsocket);
            sm->clientsocket = (SOCKET) -1;
        }
        pclog("Softmodem: TCP connect to %s:%u failed -> BUSY\n", host, (unsigned) port);
        sm->state = SM_STATE_BUSY;
        modem_line_tone_set_state(&sm->line_tone, MODEM_LINE_TONE_BUSY);
        return;
    }

    sm->tcp_connecting  = true;
    sm->tcp_connected   = false;
    sm->ring_elapsed_ms = 0;
    sm->ring_answer_ms  = 2600;
    sm->state           = SM_STATE_RINGBACK;
    modem_line_tone_set_state(&sm->line_tone, MODEM_LINE_TONE_RINGBACK);
}

/* Keep the other modems silent from going off-hook until the call goes through or fails. */
static void
sm_update_speaker(modem_softmodem_t *sm)
{
    bool speaker = sm->off_hook && sm->state != SM_STATE_ON_HOOK && sm->state != SM_STATE_V90_DATA
        && sm->state != SM_STATE_HUNGUP;

    if (speaker != sm->speaker) {
        sm->speaker = speaker;
        modem_sound_softmodem(speaker);
    }
}

static void
sm_hangup(modem_softmodem_t *sm)
{
    sm_end_v90_call(sm);
    sm_teardown_data(sm);
    modem_line_tone_set_state(&sm->line_tone, MODEM_LINE_TONE_SILENCE);
    sm->state           = SM_STATE_ON_HOOK;
    sm->dial_len        = 0;
    sm->dial_buf[0]     = '\0';
    sm->inter_digit_ms  = 0;
    sm->ring_elapsed_ms = 0;
    sm->is_local_ip     = false;
    sm_update_speaker(sm);
    sm_update_gpi(sm, sm->gpi_state & ~(SM_GPIO_LINE1_LCS | SM_GPIO_LINE1_RI));
}

static void
sm_process_block_8k(modem_softmodem_t *sm, const int16_t *tx_8k, int16_t *rx_8k)
{
    switch (sm->state) {
        case SM_STATE_DIAL_TONE:
            v90m_dtmf_rx(sm->dtmf, tx_8k, SM_BLOCK_8K);
            if (v90m_dtmf_active(sm->dtmf) || sm->dial_len > 0) {
                modem_line_tone_set_state(&sm->line_tone, MODEM_LINE_TONE_SILENCE);
                sm->state          = SM_STATE_DIALING;
                sm->inter_digit_ms = 0;
            }
            for (int i = 0; i < SM_BLOCK_8K; i++)
                rx_8k[i] = modem_line_tone_sample(&sm->line_tone);
            break;

        case SM_STATE_DIALING:
            v90m_dtmf_rx(sm->dtmf, tx_8k, SM_BLOCK_8K);
            if (v90m_dtmf_active(sm->dtmf))
                sm->inter_digit_ms = 0;
            else
                sm->inter_digit_ms += 20;

            memset(rx_8k, 0, SM_BLOCK_8K * sizeof(int16_t));
            if (sm->dial_len > 0 && sm->inter_digit_ms >= SM_DIAL_TIMEOUT_MS)
                sm_resolve_and_dial(sm);
            break;

        case SM_STATE_RINGBACK:
            for (int i = 0; i < SM_BLOCK_8K; i++)
                rx_8k[i] = modem_line_tone_sample(&sm->line_tone);
            sm->ring_elapsed_ms += 20;
            if (sm->ring_elapsed_ms >= sm->ring_answer_ms && (sm->is_local_ip || sm->tcp_connected))
                sm_start_v90_call(sm, false);
            break;

        case SM_STATE_BUSY:
            for (int i = 0; i < SM_BLOCK_8K; i++)
                rx_8k[i] = modem_line_tone_sample(&sm->line_tone);
            break;

        case SM_STATE_V90_TRAINING:
        case SM_STATE_V90_DATA:
            /* Pump queued downstream bytes from PPP/SLIP/RAS/TCP into v90modem. */
            if (sm->state == SM_STATE_V90_DATA && sm->data_active && !sm->hold) {
                int space    = v90m_put_space();
                int used_v90 = v90m_put_used();
                int room_wm  = (used_v90 < SM_V90_TX_WATERMARK) ? (SM_V90_TX_WATERMARK - used_v90) : 0;
                int avail    = (int) fifo8_num_used(&sm->rx_data);

                if (space > room_wm)
                    space = room_wm;
                if (space > 0 && avail > 0) {
                    uint8_t chunk[1024];
                    int     n = space < avail ? space : avail;
                    if (n > (int) sizeof(chunk))
                        n = (int) sizeof(chunk);
                    for (int i = 0; i < n; i++)
                        chunk[i] = fifo8_pop(&sm->rx_data);
                    v90m_put_data(chunk, n);
                }
            }

            v90m_process_block(tx_8k, rx_8k, SM_BLOCK_8K, sm->law);

            if (v90m_is_hungup()) {
                sm_end_v90_call(sm);
                sm_teardown_data(sm);
                sm->state = SM_STATE_HUNGUP;
            }
            break;

        case SM_STATE_ON_HOOK:
        case SM_STATE_HUNGUP:
        default:
            memset(rx_8k, 0, SM_BLOCK_8K * sizeof(int16_t));
            break;
    }
}

/* Whether an incoming caller is still there. A disconnection only shows up once everything sent
   before it has been read, so that is kept for when the call gets through. */
static bool
sm_caller_waiting(modem_softmodem_t *sm)
{
    int wouldblock = 0;
    int want       = SM_EARLY_RX_BUF_SIZE - sm->early_rx_count;
    int res;

    if (want <= 0)
        return true;

    res = plat_netsocket_receive(sm->waitingclientsocket, &sm->early_rx_buf[sm->early_rx_count],
                                 (unsigned int) want, &wouldblock);
    if (res > 0)
        sm->early_rx_count += res;
    return res > 0 || (res < 0 && wouldblock);
}

/* 1 ms periodic timer for PPP/SLIP/VServer/TCP socket polling and incoming ring. */
static void
sm_tick_1ms(void *priv)
{
    modem_softmodem_t *sm = (modem_softmodem_t *) priv;

    timer_advance_u64(&sm->tick_timer, 1000 * TIMER_USEC);

#ifdef ENABLE_VSERVER
    if (sm->vserver)
        vserver_tick(sm->vserver);
#endif
#ifdef ENABLE_VSERVER_NETBEUI
    if (sm->nbf && (sm->ras_active || (sm->ppp_active && sm->ppp_ctx && ppp_nbf_ready(sm->ppp_ctx))))
        nbf_tick(sm->nbf);
#endif
#ifdef ENABLE_VSERVER_IPX
    if (sm->ipx && sm->ppp_active && sm->ppp_ctx && ppp_ipx_ready(sm->ppp_ctx))
        ipx_tick(sm->ipx);
#endif

    if (sm->ppp_active && sm->ppp_ctx) {
        ppp_timer_tick(sm->ppp_ctx);
        if (sm->ppp_ctx->state == PPP_STATE_DEAD) {
            sm_log(sm->log, "Softmodem: PPP timer closed link\n");
            sm_hangup_after_data(sm);
        }
    }

    if (sm->slip_auth_ctx && sm->slip_auth_ctx->active && slip_auth_tick(sm->slip_auth_ctx)) {
        sm_log(sm->log, "Softmodem: SLIP auth timeout\n");
        sm_hangup_after_data(sm);
    }

    if (sm->closing)
        sm_closing_tick(sm);

    /* Non-blocking TCP outgoing connect completion while ringing. */
    if (sm->tcp_connecting && sm->clientsocket != (SOCKET) -1) {
        int status = plat_netsocket_connected(sm->clientsocket);
        if (status == 1) {
            sm->tcp_connecting = false;
            sm->tcp_connected  = true;
        } else if (status < 0) {
            plat_netsocket_close(sm->clientsocket);
            sm->clientsocket   = (SOCKET) -1;
            sm->tcp_connecting = false;
            sm->tcp_connected  = false;
            /* Nobody picked up: keep ringing until the driver gives up with NO ANSWER. */
            if (status == -2)
                sm_log(sm->log, "Softmodem: No answer\n");
            else if (sm->state == SM_STATE_RINGBACK) {
                sm->state = SM_STATE_BUSY;
                modem_line_tone_set_state(&sm->line_tone, MODEM_LINE_TONE_BUSY);
            }
        }
    }

    /* Active TCP socket TX/RX in data mode. */
    if (sm->state == SM_STATE_V90_DATA && sm->data_active && !sm->is_local_ip && sm->clientsocket != (SOCKET) -1) {
        if (sm->tcp_tx_count > 0) {
            int wouldblock = 0;
            int res        = plat_netsocket_send(sm->clientsocket, sm->tcp_tx_buf, sm->tcp_tx_count, &wouldblock);
            if (res > 0) {
                sm->tx_stall_ms = 0;
                if (res == sm->tcp_tx_count) {
                    sm->tcp_tx_count = 0;
                } else {
                    memmove(sm->tcp_tx_buf, &sm->tcp_tx_buf[res], (size_t) (sm->tcp_tx_count - res));
                    sm->tcp_tx_count -= res;
                }
            } else if (!wouldblock) {
                sm_log(sm->log, "Softmodem: TCP send error -> hangup\n");
                sm_end_v90_call(sm);
                sm_teardown_data(sm);
                sm->state = SM_STATE_HUNGUP;
                return;
            } else if (sm->send_deadline_ms && ++sm->tx_stall_ms >= sm->send_deadline_ms) {
                sm_log(sm->log, "Softmodem: TCP send deadline exceeded -> hangup\n");
                sm_end_v90_call(sm);
                sm_teardown_data(sm);
                sm->state = SM_STATE_HUNGUP;
                return;
            }
        }

        if (sm->early_rx_count > 0) {
            if (sm->telnet_mode)
                sm_process_telnet(sm, sm->early_rx_buf, sm->early_rx_count);
            else
                sm_push_downstream(sm, sm->early_rx_buf, sm->early_rx_count);
            sm->early_rx_count = 0;
        }

        if (sm->clientsocket != (SOCKET) -1) {
            uint8_t buf[1024];
            int     wouldblock = 0;
            int     avail      = (int) fifo8_num_free(&sm->rx_data);
            int     want       = avail < (int) sizeof(buf) ? avail : (int) sizeof(buf);
            if (want > 0) {
                int res = plat_netsocket_receive(sm->clientsocket, buf, want, &wouldblock);
                if (res > 0) {
                    if (sm->telnet_mode)
                        sm_process_telnet(sm, buf, res);
                    else
                        sm_push_downstream(sm, buf, res);
                } else if (res == 0 || !wouldblock) {
                    sm_log(sm->log, "Softmodem: TCP peer closed -> hangup\n");
                    sm_hangup_after_data(sm);
                }
            }
        }
    }

    /* Incoming TCP call handling when on-hook. */
    if (!sm->off_hook && sm->serversocket != (SOCKET) -1) {
        if (sm->waitingclientsocket == (SOCKET) -1) {
            sm->waitingclientsocket = plat_netsocket_accept(sm->serversocket);
            if (sm->waitingclientsocket != (SOCKET) -1) {
                sm->incoming_ringing = true;
                sm->incoming_ring_ms = 0;
                sm->early_rx_count   = 0;
                sm_log(sm->log, "Softmodem: Incoming TCP call -> RING\n");
            }
        }
        if (sm->incoming_ringing && !sm_caller_waiting(sm)) {
            sm_log(sm->log, "Softmodem: Caller hung up before the call was answered\n");
            plat_netsocket_close(sm->waitingclientsocket);
            sm->waitingclientsocket = (SOCKET) -1;
            sm->incoming_ringing    = false;
            sm->early_rx_count      = 0;
            sm_update_gpi(sm, sm->gpi_state & ~SM_GPIO_LINE1_RI);
        }
        if (sm->incoming_ringing) {
            int      ri_on = modem_line_tone_ring_on(sm->region, sm->incoming_ring_ms);
            uint16_t gpi   = sm->gpi_state;
            if (ri_on)
                gpi |= SM_GPIO_LINE1_RI;
            else
                gpi &= ~SM_GPIO_LINE1_RI;
            sm_update_gpi(sm, gpi);
            sm->incoming_ring_ms++;
        }
    }
}

/* ---- Public API ---- */

void
softmodem_set_rate(modem_softmodem_t *sm, uint32_t rate)
{
    if (!sm || rate < 7200 || rate > 48000)
        return;
    if (sm->codec_rate != rate) {
        sm_log(sm->log, "Softmodem: Codec sample rate set to %u Hz\n", rate);
        if (sm->off_hook) {
            sm_change_rate(sm, rate);
        } else {
            sm->codec_rate = rate;
            sm_init_resamplers(sm);
        }
    }
}

void
softmodem_set_gpo(modem_softmodem_t *sm, uint16_t gpo)
{
    bool new_oh;

    if (!sm)
        return;
    sm->gpo_state = gpo;
    new_oh        = (gpo & SM_GPIO_LINE1_OH) != 0;
    if (new_oh == sm->off_hook)
        return;

    sm->off_hook = new_oh;
    if (new_oh) {
        sm_log(sm->log, "Softmodem: OFF-HOOK\n");
        sm_init_resamplers(sm);
        memset(sm->rx_8k_hist, 0, sizeof(sm->rx_8k_hist));
        v90m_dtmf_reset(sm->dtmf);
        sm->dial_len        = 0;
        sm->dial_buf[0]     = '\0';
        sm->inter_digit_ms  = 0;
        sm->ring_elapsed_ms = 0;
        sm_update_gpi(sm, (sm->gpi_state & ~SM_GPIO_LINE1_RI) | SM_GPIO_LINE1_LCS);

        if (sm->incoming_ringing && sm->waitingclientsocket != (SOCKET) -1) {
            sm->incoming_ringing    = false;
            sm->clientsocket        = sm->waitingclientsocket;
            sm->waitingclientsocket = (SOCKET) -1;
            sm->is_local_ip         = false;
            sm->tcp_connected       = true;
            sm_start_v90_call(sm, true); /* the guest is the one answering */
        } else {
            sm->state = SM_STATE_DIAL_TONE;
            modem_line_tone_set_state(&sm->line_tone, MODEM_LINE_TONE_DIAL);
        }
        sm_update_speaker(sm);
    } else {
        sm_log(sm->log, "Softmodem: ON-HOOK\n");
        sm_hangup(sm);
    }
}

void
softmodem_call(modem_softmodem_t *sm, const char *number, bool internet, uint32_t port_speed)
{
    if (!sm)
        return;
    sm->courier = port_speed;
    sm->hold    = false;
    softmodem_set_gpo(sm, sm->gpo_state | SM_GPIO_LINE1_OH);
    if (sm->state != SM_STATE_DIAL_TONE) /* that answered a call */
        return;
    snprintf(sm->dial_buf, sizeof(sm->dial_buf), "%s", internet ? "0000" : number);
    sm->dial_len = (int) strlen(sm->dial_buf);
    sm_resolve_and_dial(sm);
}

bool
softmodem_online(const modem_softmodem_t *sm)
{
    return sm->state == SM_STATE_V90_DATA && sm->data_active;
}

void
softmodem_hold(modem_softmodem_t *sm, bool hold)
{
    sm->hold = hold;
}

int
softmodem_data_read(modem_softmodem_t *sm, uint8_t *data, int len)
{
    int n = 0;

    while (n < len && softmodem_online(sm) && fifo8_num_used(&sm->rx_data) > 0)
        data[n++] = fifo8_pop(&sm->rx_data);
    return n;
}

int
softmodem_data_write(modem_softmodem_t *sm, const uint8_t *data, int len)
{
    int n = 0;

    /* Any byte can end the call. */
    while (n < len && softmodem_online(sm) && sm->tcp_tx_count < (SM_TCP_TX_BUF_SIZE / 2))
        sm_handle_upstream_byte(sm, data[n++]);
    return n;
}

void
softmodem_sample(modem_softmodem_t *sm, int16_t tx_sample,
                 int16_t *rx_sample)
{
    int16_t out_rx = 0;

    if (!sm || !sm->off_hook) {
        if (rx_sample)
            *rx_sample = 0;
        return;
    }

    if (sm->codec_rate == SM_LINE_RATE) {
        sm->tx_8k_buf[sm->tx_8k_count++] = tx_sample;
    } else {
        int16_t ds_out[4];
        int     n = sm_rs_push(&sm->rs_down, (float) tx_sample, ds_out, 4);
        for (int i = 0; i < n && sm->tx_8k_count < (SM_BLOCK_8K * 2); i++)
            sm->tx_8k_buf[sm->tx_8k_count++] = ds_out[i];
    }

    while (sm->tx_8k_count >= SM_BLOCK_8K) {
        int16_t rx_8k[SM_BLOCK_8K];

        sm_process_block_8k(sm, sm->tx_8k_buf, rx_8k);
        sm_update_speaker(sm);
        memcpy(&sm->rx_8k_hist[sm->rx_8k_hist_pos], rx_8k, sizeof(rx_8k)); /* a whole number of blocks */
        sm->rx_8k_hist_pos = (sm->rx_8k_hist_pos + SM_BLOCK_8K) % SM_RX_HIST_SIZE;
        sm->tx_8k_count -= SM_BLOCK_8K;
        if (sm->tx_8k_count > 0)
            memmove(sm->tx_8k_buf, &sm->tx_8k_buf[SM_BLOCK_8K],
                    (size_t) sm->tx_8k_count * sizeof(int16_t));

        if (sm->codec_rate == SM_LINE_RATE) {
            sm_rx_ring_push(sm, rx_8k, SM_BLOCK_8K);
        } else {
            for (int i = 0; i < SM_BLOCK_8K; i++) {
                int16_t us_out[4];
                int     n = sm_rs_push(&sm->rs_up, (float) rx_8k[i], us_out, 4);
                if (n > 0)
                    sm_rx_ring_push(sm, us_out, n);
            }
        }
    }

    if (sm->rx_ring_wr != sm->rx_ring_rd) {
        out_rx = sm->rx_codec_ring[sm->rx_ring_rd % SM_RX_RING_SIZE];
        sm->rx_ring_rd++;
    }

    if (rx_sample)
        *rx_sample = out_rx;
}

void
softmodem_reset(modem_softmodem_t *sm)
{
    int early_rx_count;

    if (!sm)
        return;
    sm->off_hook  = false;
    sm->gpo_state = 0;

    /* A caller who is still ringing stays on the line. Drivers reset the
       modem when Windows opens it, which can be in the middle of a ring. */
    early_rx_count = sm->incoming_ringing ? sm->early_rx_count : 0;
    sm_hangup(sm);
    sm->early_rx_count = early_rx_count;
    sm_init_resamplers(sm);
}

modem_softmodem_t *
softmodem_init(softmodem_gpi_cb_t gpi_cb, void *gpi_priv)
{
    modem_softmodem_t *sm = (modem_softmodem_t *) calloc(1, sizeof(modem_softmodem_t));
    const char        *phonebook;
    const char        *u;
    const char        *p;
    int                verbose = 0;

    if (!sm)
        return NULL;

    sm->log                 = log_open("Si3036 Softmodem");
    sm->gpi_cb              = gpi_cb;
    sm->gpi_priv            = gpi_priv;
    sm->codec_rate          = SM_LINE_RATE;
    sm->clientsocket        = (SOCKET) -1;
    sm->serversocket        = (SOCKET) -1;
    sm->waitingclientsocket = (SOCKET) -1;
    memset(sm->mac, 0xfc, sizeof(sm->mac));

    sm->region          = modem_sound_resolve_region(device_get_config_int("sound_region"));
    sm->standard        = device_get_config_int("modem_standard");
    if (sm->standard <= MODEM_SOUND_STD_AUTO || sm->standard >= MODEM_SOUND_STD_COUNT)
        sm->standard = MODEM_SOUND_STD_V90;
    sm->v8bis           = device_get_config_int("v8bis") != 0;
    sm->listen_port     = device_get_config_int("listen_port");
    sm->telnet_mode     = device_get_config_int("telnet_mode");
    sm->connection_type = device_get_config_int("connection_type");
    sm->ccp_direction   = device_get_config_int("ccp_direction");
    sm->ppp_keepalive   = device_get_config_int("ppp_keepalive_interval");
    sm->send_deadline_ms = (uint32_t) device_get_config_int("send_deadline");

#ifdef ENABLE_MODEM_ADVANCED_CONFIG
    /* For a device without these options. */
    PPP_CONFIG_APPLY_AUTOMATIC(sm, PPP_SECURITY_AUTOMATIC);
    sm->ppp_auth_type              = device_get_config_int_ex("ppp_auth_type", (int) sm->ppp_auth_type);
    sm->mppe_bitmask               = device_get_config_int_ex("mppe_bitmask", (int) sm->mppe_bitmask);
    sm->ppp_compression            = device_get_config_int_ex("ppp_compression", (int) sm->ppp_compression);
    sm->ccp_mode                   = device_get_config_int_ex("ccp_mode", (int) sm->ccp_mode);
    sm->mppe_key_state_mode        = device_get_config_int_ex("mppe_key_state_mode", (int) sm->mppe_key_state_mode);
    sm->mppe_format                = device_get_config_int_ex("mppe_format", (int) sm->mppe_format);
    sm->ipcp_dns_wins_mode         = device_get_config_int_ex("ipcp_dns_wins_mode", (int) sm->ipcp_dns_wins_mode);
    sm->ipcp_vj_header_compression = device_get_config_int_ex("ipcp_vj_header_compression", (int) sm->ipcp_vj_header_compression);
    sm->ppp_acfc                   = device_get_config_int_ex("ppp_acfc", (int) sm->ppp_acfc);
    sm->ppp_pfc                    = device_get_config_int_ex("ppp_pfc", (int) sm->ppp_pfc);
    sm->ppp_numbered_mode          = device_get_config_int_ex("ppp_numbered_mode", (int) sm->ppp_numbered_mode);
    sm->ppp_numbered_window        = device_get_config_int_ex("ppp_numbered_window", (int) sm->ppp_numbered_window);
    sm->ppp_sdp                    = device_get_config_int_ex("ppp_sdp", (int) sm->ppp_sdp);
    sm->ppp_compound               = device_get_config_int_ex("ppp_compound", (int) sm->ppp_compound);
    sm->ppp_fcs                    = device_get_config_int_ex("ppp_fcs", (int) sm->ppp_fcs);
    sm->ppp_lqm                    = device_get_config_int_ex("ppp_lqm", (int) sm->ppp_lqm);
#    ifdef ENABLE_MODEM_IPV6
    sm->ppp_ipv6 = device_get_config_int_ex("ppp_ipv6", (int) sm->ppp_ipv6);
#    else
    sm->ppp_ipv6 = PPP_IPV6_DISABLED;
#    endif
#else
    {
        int security = device_get_config_int("ppp_security");
        PPP_CONFIG_APPLY_AUTOMATIC(sm, security);
    }
#endif

    u = device_get_config_string("username");
    p = device_get_config_string("password");
    if (u)
        strncpy(sm->username, u, sizeof(sm->username) - 1);
    if (p)
        strncpy(sm->password, p, sizeof(sm->password) - 1);

    sm->ppp_dns1 = sm_parse_ipv4(device_get_config_string("ppp_dns1"));
    sm->ppp_dns2 = sm_parse_ipv4(device_get_config_string("ppp_dns2"));

    phonebook = device_get_config_string("phonebook_file");
    if (phonebook && phonebook[0] != '\0')
        sm_read_phonebook(sm, phonebook);

    modem_line_tone_init(&sm->line_tone, sm->region, SM_LINE_RATE);
    /* Smart Link's driver reports NO DIALTONE on an interrupted one, so only play that
       if the region was picked by hand. */
    sm->line_tone.steady_dial = device_get_config_int("sound_region") < 0;
    sm->law = modem_sound_region_law(sm->region);

#if defined(ENABLE_MODEM_LOG) && defined(ENABLE_MODEM_DEBUG)
    verbose = softmodem_do_log ? 1 : 0;
#endif
    sm->v90m_cbs.on_rx_data      = sm_v90_on_rx_data;
    sm->v90m_cbs.on_connected    = sm_v90_on_connected;
    sm->v90m_cbs.on_disconnected = sm_v90_on_disconnected;
    sm->v90m_cbs.priv            = sm;
    v90m_init(verbose);

    sm->dtmf = v90m_dtmf_create(sm_dtmf_callback, sm);
    fifo8_create(&sm->rx_data, MODEM_DATA_FIFO_SIZE);
    sm->cslip_ctx = cslip_init(sm->log);

    if (sm->listen_port > 0) {
        sm->serversocket = plat_netsocket_create_server(NET_SOCKET_TCP, (uint16_t) sm->listen_port);
        if (sm->serversocket == (SOCKET) -1)
            sm_log(sm->log, "Softmodem: Failed to listen on port %d\n", sm->listen_port);
    }

    sm_init_resamplers(sm);
    timer_add(&sm->tick_timer, sm_tick_1ms, sm, 0);
    timer_on_auto(&sm->tick_timer, 1000.0);

    return sm;
}

void
softmodem_close(modem_softmodem_t *sm)
{
    if (!sm)
        return;

    timer_disable(&sm->tick_timer);
    sm_hangup(sm);

    if (sm->waitingclientsocket != (SOCKET) -1)
        plat_netsocket_close(sm->waitingclientsocket);
    if (sm->serversocket != (SOCKET) -1)
        plat_netsocket_close(sm->serversocket);

    v90m_dtmf_destroy(sm->dtmf);
    v90m_destroy();

#ifdef ENABLE_VSERVER
    vserver_close(sm->vserver);
#endif
#ifdef ENABLE_VSERVER_NETBEUI
    nbf_close(sm->nbf);
#endif
#ifdef ENABLE_VSERVER_IPX
    ipx_close(sm->ipx);
#endif
    if (sm->cslip_ctx)
        cslip_close(sm->cslip_ctx);

    fifo8_destroy(&sm->rx_data);
    if (sm->card)
        netcard_close(sm->card);
    log_close(sm->log);
    free(sm);
}

// clang-format off
const device_config_t softmodem_config[] = {
    {
        .name           = "codec_revision",
        .description    = "Codec",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0x22,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "PCTEL",      .value = 0x21 },
            { .description = "Smart Link", .value = 0x22 },
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "sound_region",
        .description    = "Telephone Tone Region",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = MODEM_SOUND_REGION_SYSTEM_LANGUAGE,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            MODEM_SOUND_REGION_SELECTION,
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "modem_standard",
        .description    = "Modem Standard",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = MODEM_SOUND_STD_V90,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "V.21 (300 bps)",      .value = MODEM_SOUND_STD_V21 },
            { .description = "V.22 (1200 bps)",     .value = MODEM_SOUND_STD_V22 },
            { .description = "V.22bis (2400 bps)",  .value = MODEM_SOUND_STD_V22BIS },
            { .description = "V.32 (9600 bps)",     .value = MODEM_SOUND_STD_V32 },
            { .description = "V.32bis (14400 bps)", .value = MODEM_SOUND_STD_V32BIS },
            { .description = "V.34 (33600 bps)",    .value = MODEM_SOUND_STD_V34 },
            { .description = "K56flex",             .value = MODEM_SOUND_STD_K56FLEX },
            { .description = "X2 (56K)",            .value = MODEM_SOUND_STD_X2 },
            { .description = "V.90 (56000 bps)",    .value = MODEM_SOUND_STD_V90 },
            { .description = "V.92",                .value = MODEM_SOUND_STD_V92 },
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "v8bis",
        .description    = "V.8bis negotiation",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "listen_port",
        .description    = "TCP/IP listening port",
        .type           = CONFIG_SPINNER,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = {
            .min =     0,
            .max = 32767
        },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "phonebook_file",
        .description    = "Phonebook File",
        .type           = CONFIG_FNAME,
        .default_string = NULL,
        .file_filter    = "Text files (*.txt)|*.txt",
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "telnet_mode",
        .description    = "Telnet emulation",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "connection_type",
        .description    = "Connection Type",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = MODEM_TYPE_PPP,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "PPP",                                .value = MODEM_TYPE_PPP },
            { .description = "SLIP",                               .value = MODEM_TYPE_SLIP },
            { .description = "CSLIP",                              .value = MODEM_TYPE_CSLIP },
#ifdef ENABLE_VSERVER_NETBEUI
            { .description = "Microsoft RAS (WFW 3.11 / NT 3.1)", .value = MODEM_TYPE_RAS },
#endif
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "username",
        .description    = "Username",
        .type           = CONFIG_STRING,
        .default_string = "",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "password",
        .description    = "Password",
        .type           = CONFIG_STRING,
        .default_string = "",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
#ifndef ENABLE_MODEM_ADVANCED_CONFIG
    {
        .name           = "ppp_security",
        .description    = "PPP Compression and Encryption",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = PPP_SECURITY_AUTOMATIC,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Automatic",    .value = PPP_SECURITY_AUTOMATIC },
            { .description = "Off",          .value = PPP_SECURITY_OFF },
            { .description = "Require MPPE", .value = PPP_SECURITY_REQUIRE },
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
#else
    {
        .name           = "ppp_auth_type",
        .description    = "PPP authentication",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = PPP_AUTH_CONFIG_AUTOMATIC,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Automatic",           .value = PPP_AUTH_CONFIG_AUTOMATIC },
            { .description = "None",                .value = PPP_AUTH_CONFIG_NONE },
            { .description = "PAP",                 .value = PPP_AUTH_CONFIG_PAP },
            { .description = "CHAP (MD5)",          .value = PPP_AUTH_CONFIG_CHAP_MD5 },
            { .description = "MS-CHAP",             .value = PPP_AUTH_CONFIG_MSCHAP },
            { .description = "MS-CHAPv2",           .value = PPP_AUTH_CONFIG_MSCHAPV2 },
            { .description = "CHAP (SHA-1)",        .value = PPP_AUTH_CONFIG_CHAP_SHA1 },
            { .description = "CHAP (SHA-256)",      .value = PPP_AUTH_CONFIG_CHAP_SHA256 },
            { .description = "CHAP (SHA-384)",      .value = PPP_AUTH_CONFIG_CHAP_SHA384 },
            { .description = "CHAP (SHA-512)",      .value = PPP_AUTH_CONFIG_CHAP_SHA512 },
            { .description = "EAP (MD5-Challenge)", .value = PPP_AUTH_CONFIG_EAP },
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "mppe_bitmask",
        .description    = "MPPE key strength policy",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = CCP_MPPE_AUTOMATIC,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Automatic",                      .value = CCP_MPPE_AUTOMATIC },
            { .description = "Required (strongest offered)",   .value = CCP_MPPE_REQUIRED_ANY },
            { .description = "Disabled",                       .value = CCP_MPPE_DISABLED },
            { .description = "40-Bit",                         .value = CCP_MPPE_40 },
            { .description = "56-Bit",                         .value = CCP_MPPE_56 },
            { .description = "40+56-Bit (require 40-Bit)",     .value = CCP_MPPE_40 | CCP_MPPE_56 },
            { .description = "128-Bit",                        .value = CCP_MPPE_128 },
            { .description = "40+128-Bit (require 40-Bit)",    .value = CCP_MPPE_40 | CCP_MPPE_128 },
            { .description = "56+128-Bit (require 56-Bit)",    .value = CCP_MPPE_56 | CCP_MPPE_128 },
            { .description = "40+56+128-Bit (require 40-Bit)", .value = CCP_MPPE_40 | CCP_MPPE_56 | CCP_MPPE_128 },
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "ppp_compression",
        .description    = "PPP payload compression",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = PPP_COMPRESSION_PREFER_MPPC,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Disabled",                                            .value = PPP_COMPRESSION_DISABLED },
            { .description = "Prefer Stac LZS Extended to MPPC",                    .value = PPP_COMPRESSION_PREFER_LZS },
            { .description = "Prefer MPPC to Stac LZS Extended",                    .value = PPP_COMPRESSION_PREFER_MPPC },
            { .description = "Prefer Predictor Type 1 to Stac LZS Extended / MPPC", .value = PPP_COMPRESSION_PREFER_PREDICTOR },
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "ccp_mode",
        .description    = "CCP negotiation mode",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = PPP_CCP_MODE_ENABLED,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Enabled",                                 .value = PPP_CCP_MODE_ENABLED },
            { .description = "Disabled (skip CCP phase entirely)",      .value = PPP_CCP_MODE_DISABLED },
            { .description = "Passive (respond to peer requests only)", .value = PPP_CCP_MODE_PASSIVE },
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
#endif
    {
        .name           = "ppp_dns1",
        .description    = "PPP Primary DNS Server",
        .type           = CONFIG_STRING,
        .default_string = "",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "ppp_dns2",
        .description    = "PPP Secondary DNS Server",
        .type           = CONFIG_STRING,
        .default_string = "",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "ccp_direction",
        .description    = "CCP Directional Negotiation",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = PPP_CCP_DIRECTION_BIDIRECTIONAL,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Bidirectional",        .value = PPP_CCP_DIRECTION_BIDIRECTIONAL },
            { .description = "Transmit-Only",        .value = PPP_CCP_DIRECTION_TRANSMIT_ONLY },
            { .description = "Receive-Only",         .value = PPP_CCP_DIRECTION_RECEIVE_ONLY },
            { .description = "Asymmetric Preferred", .value = PPP_CCP_DIRECTION_ASYMMETRIC_PREFERRED },
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "ppp_keepalive_interval",
        .description    = "PPP Keepalive Interval (seconds, 0 = off)",
        .type           = CONFIG_SPINNER,
        .default_string = NULL,
        .default_int    = PPP_KEEPALIVE_DEFAULT_S,
        .file_filter    = NULL,
        .spinner        = {
            .min =    0,
            .max = 3600
        },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "send_deadline",
        .description    = "TCP send timeout",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Off",  .value = 0 },
            { .description = "5 s",  .value = 5000 },
            { .description = "10 s", .value = 10000 },
            { .description = "30 s", .value = 30000 },
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on
