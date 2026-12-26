#include "k56flex_v8bis.h"

#include <math.h>
#include <spandsp.h>
#include <stdlib.h>
#include <string.h>

#define RATE 8000
/* CRe/CRd detection: 10 ms Goertzel windows, one every 5 ms (two staggered
   accumulators), and a tone is accepted once qualifying windows span the
   required time, whatever its phase against our sample count.  Fixed 20 ms
   blocks made acceptance depend on that phase: the 7910 path's gateway mutes
   the card's CRe after 23-32 ms, and two blocks caught it on 24% of phases
   (docs/k56flex_implementation.md, 27 October). */
#define WIN 80
#define HOP (WIN/2)
#define DETECT_MS 120                 /* a clean dual tone, by default */
static unsigned detect_samples(unsigned cfg_ms)
{
    /* K56FLEX_DETECT_MS: shorter acceptance for a tone a gateway clips.
       K56FLEX_DETECT_BLOCKS=N, the earlier 20 ms-block form, accepted N-1
       blocks plus a partial one: (N-1)*20 ms, at least 20. */
    const char *e = getenv("K56FLEX_DETECT_MS"), *b = getenv("K56FLEX_DETECT_BLOCKS");
    int ms = cfg_ms ? (int) cfg_ms : DETECT_MS;
    if (e && atoi(e) > 0) ms = atoi(e);
    else if (b && atoi(b) > 0) ms = atoi(b) > 1 ? (atoi(b) - 1)*20 : 20;
    if (ms < WIN*1000/RATE) ms = WIN*1000/RATE;
    if (ms > DETECT_MS) ms = DETECT_MS;
    return (unsigned) ms*RATE/1000;
}
#define TONE_AMP 1800.0               /* per tone, linear peak */
#define DEFAULT_LISTEN_MS 3000u
#define DELAY_TX_MS 500u              /* AB9C / A8FC: "waits 500 ticks" */
#define MSG_GAP_MS 250u               /* A978/A993 wait before ACK1/NAK1 */
#define MSG_DEADLINE_MS 3200u         /* receive deadline 3200 ticks */
#define ACK_WINDOW_MS 1500u
#define PREAMBLE_MARKS 32             /* AA0D */
#define TRAILER_MARKS 16

/* Phase increments 2C00/4010, 0CCC; 30ED/4733, 3CCC at 8 kHz, 16-bit phase. */
static const double CRE1[2] = {11264.0 * RATE / 65536, 16400.0 * RATE / 65536};
static const double CRE2 = 3276.0 * RATE / 65536;
static const double CRD1[2] = {12525.0 * RATE / 65536, 18227.0 * RATE / 65536};
static const double CRD2 = 15564.0 * RATE / 65536;
#define CRE_SEG1 (72 * 32)
#define CRE_SEG2 (25 * 32)
#define CRD_SEG1 (100 * 32)
#define CRD_SEG2 (25 * 32)

typedef struct { double coeff; double s1, s2; } goertzel_t;

typedef struct {
    goertzel_t g[2];
    double sumsq;
    int n;
} det_win_t;

struct k56flex_v8bis_s {
    k56flex_v8bis_cfg_t cfg;
    k56flex_v8bis_state_t state;
    k56flex_v8bis_result_t result;
    uint64_t t;                       /* tx samples emitted */
    uint64_t state_t;                 /* t at last state entry */
    uint64_t last_change;
    /* tone detector */
    double coeff[2];
    det_win_t win[2];                 /* staggered by HOP */
    int hits;                         /* consecutive qualifying windows */
    uint64_t detect_t;
    /* tone generator */
    int tone_pos, tone_total1, tone_total2;
    const double *tone_f1;
    double tone_f2;
    double phase[2];
    /* V.21 */
    fsk_tx_state_t *ftx;
    fsk_rx_state_t *frx;
    hdlc_rx_state_t *hrx;
    uint8_t txbits[512];
    unsigned tx_n, tx_i, tx_trail;
    uint8_t peer[32];
    size_t peer_len;
    uint8_t sent[32];                 /* our last CL/MS payload, FCS stripped */
    size_t sent_len;
    bool peer_ok;
    int ack;
    int frames_seen;
    bool sent_reply;
    bool have_nak_reply;
    bool next_is_msg;                 /* after DELAY_TX: send the message, not tones */
};

static void state_enter(k56flex_v8bis_t *s, k56flex_v8bis_state_t st)
{
    s->state = st;
    s->state_t = s->t;
    s->last_change = s->t;
}

static void fail(k56flex_v8bis_t *s, k56flex_v8bis_result_t r)
{
    s->result = r;
    state_enter(s, K56V8B_FAILED);
}

/* Retune both windows to a tone pair and restart them, the second HOP
   samples behind the first. */
static void detector_tune(k56flex_v8bis_t *s, const double f[2])
{
    int i, j;
    for (i = 0; i < 2; ++i) s->coeff[i] = 2.0 * cos(2.0 * M_PI * f[i] / RATE);
    for (j = 0; j < 2; ++j) {
        memset(&s->win[j], 0, sizeof(s->win[j]));
        for (i = 0; i < 2; ++i) s->win[j].g[i].coeff = s->coeff[i];
    }
    s->win[1].n = HOP;
    s->hits = 0;
}

static unsigned ms_since(const k56flex_v8bis_t *s, uint64_t from)
{
    return (unsigned)((s->t - from) * 1000 / RATE);
}

static int tx_get_bit(void *user)
{
    k56flex_v8bis_t *s = user;
    if (s->tx_i < s->tx_n) return s->txbits[s->tx_i++];
    ++s->tx_trail;
    return 1;
}

static void rx_put_bit(void *user, int bit)
{
    k56flex_v8bis_t *s = user;
    hdlc_rx_put_bit(s->hrx, bit);
}

bool k56flex_v8bis_peer_acceptable(const uint8_t *p, size_t len)
{
    unsigned type;
    int flex;
    /* Header (5), NS length, and the shortest NS block (7, checked by
     * k56flex_v8bis_ns_offset): 13.  The MultiTech MT5634MU (Lucent) sends
     * exactly that, its version octet last: 11 c9 80 80 80 07 b5 02 00 94
     * 01 83 82. */
    if (!p || len < 13) return false;
    type = p[0] >> 4;
    if (type != 1) return false;                 /* revision-1 MS/CL octets are 11/12 */
    if ((p[0] & 0x0f) != 1 && (p[0] & 0x0f) != 2) return false;
    /* The version octet is found through the parameter blocks: a Rockwell
     * client's three-octet NPar block puts it at 15, not 13. */
    flex = k56flex_v8bis_flex_version(p, len);
    if (flex < 0) return false;
    /* AC6D's documented values, plus the Rockwell rule: a client (bit 6
     * clear) sharing our version bit 1.  That admits the client's CL offer
     * 0x03, which Patton answers with 0x42 (overlay 11 PM2E43..2E47). */
    return flex == 0x21 || (!(flex & 0x40) && (flex & 0x02));
}

/* What a Rockwell client requires of the server (WIN95AC 100A4927..100A4972):
 * bit 6 set and a version bit in common with its own 0x03. */
static bool server_acceptable(const uint8_t *p, size_t len)
{
    int flex = k56flex_v8bis_flex_version(p, len);
    return len >= 1 && (p[0] >> 4) == 1 && flex >= 0 && (flex & 0x40) && (flex & 0x03);
}

static void on_frame(void *user, const uint8_t *pkt, int len, int ok)
{
    k56flex_v8bis_t *s = user;
    if (!ok || len < 1) return;
    ++s->frames_seen;
    if (len == 1 && (pkt[0] == 0x14 || pkt[0] == 0x18)) {
        s->ack = pkt[0] == 0x14 ? 1 : 2;
        return;
    }
    if ((pkt[0] == 0x11 || pkt[0] == 0x12) && !s->peer_len
        && (size_t)len <= sizeof(s->peer)) {
        memcpy(s->peer, pkt, (size_t)len);
        s->peer_len = (size_t)len;
        s->peer_ok = s->cfg.client_model ? server_acceptable(pkt, (size_t)len)
                                         : k56flex_v8bis_peer_acceptable(pkt, (size_t)len);
    }
}

/* K56FLEX_CLIENT_MS_HEX=<hex octets>: experiment.  Replaces the client
 * model's MS payload (FCS excluded) with these octets, at most 18, e.g. the
 * native HSF client's reply to the 7910, 11c180808009b50200948181024785:
 * no NPar block and NS octet 7 0x81 where ours sends 0x83
 * (docs/k56flex_implementation.md, 2026-10-26).  Returns the octet count,
 * 0 if unset or malformed. */
static size_t client_ms_override(uint8_t out[18])
{
    const char *e = getenv("K56FLEX_CLIENT_MS_HEX");
    size_t n = 0;

    if (!e)
        return 0;
    while (e[0] && e[1] && n < 18) {
        char h[3] = { e[0], e[1], 0 }, *end;
        unsigned long v = strtoul(h, &end, 16);

        if (*end)
            return 0;
        out[n++] = (uint8_t)v;
        e += 2;
    }
    return *e ? 0 : n;
}

/* Native HSF's client MS to the 7910 (FCS excluded): no NPar block, NS
 * octet 7 0x81 where the Rockwell model sends 0x83.  The 7910 starts
 * K56flex for this MS and not for ours (docs/k56flex_implementation.md,
 * 2026-10-26). */
static const uint8_t hsf_client_ms[15] = {
    0x11, 0xc1, 0x80, 0x80, 0x80, 0x09, 0xb5, 0x02, 0x00, 0x94, 0x81, 0x81, 0x02, 0x47, 0x85
};

static void queue_message(k56flex_v8bis_t *s, k56flex_v8bis_msg_t type)
{
    uint8_t payload[18], frame[32], bits[300];
    size_t n = s->cfg.client_model ? k56flex_v8bis_rockwell_client_payload(type, payload)
                                   : k56flex_v8bis_payload(type, s->cfg.v90_capable, s->cfg.mu_law, payload);
    size_t fn, nb, i;
    if (s->cfg.client_model && type == K56FLEX_V8BIS_MS) {
        uint8_t over[18];
        size_t on = client_ms_override(over);
        if (!on && s->cfg.hsf_client_ms) {
            int ns = k56flex_v8bis_ns_offset(s->peer, s->peer_len);
            int version = k56flex_v8bis_flex_version(s->peer, s->peer_len);
            /* Answer the compact extended CL in its own parameter layout.
               The HSF short response remains the fallback for other CLs. */
            if (s->cfg.match_peer_ms && s->peer_len == 16 && ns == 6 && s->peer[0] == 0x12
                && version >= 0 && (version & 0x42) == 0x42) {
                on = k56flex_v8bis_payload(type, s->cfg.v90_capable, s->cfg.mu_law, over);
                over[ns + 7] = 0x02;
            } else {
                memcpy(over, hsf_client_ms, sizeof(hsf_client_ms));
                on = sizeof(hsf_client_ms);
            }
        }
        if (on) {
            memcpy(payload, over, on);
            n = on;
        }
    }
    if (n > 1) {
        memcpy(s->sent, payload, n);
        s->sent_len = n;
    }
    fn = k56flex_v8bis_frame(payload, n, frame);
    nb = k56flex_v8bis_stuff(frame, fn, bits);
    s->tx_n = 0;
    for (i = 0; i < PREAMBLE_MARKS; ++i) s->txbits[s->tx_n++] = 1;
    for (i = 0; i < nb; ++i) s->txbits[s->tx_n++] = bits[i];
    s->tx_i = 0;
    s->tx_trail = 0;
    fsk_tx_restart(s->ftx, &preset_fsk_specs[s->cfg.role == K56FLEX_V8BIS_INITIATE ? FSK_V21CH1 : FSK_V21CH2]);
}

k56flex_v8bis_t *k56flex_v8bis_new(const k56flex_v8bis_cfg_t *cfg)
{
    k56flex_v8bis_t *s = calloc(1, sizeof(*s));
    int tx_ch, rx_ch;
    static const double det_f[2][2] = {{1375.0, 2002.0}, {1529.0, 2225.0}};
    if (!s) return NULL;
    s->cfg = *cfg;
    if (!s->cfg.listen_ms) s->cfg.listen_ms = DEFAULT_LISTEN_MS;
    tx_ch = cfg->role == K56FLEX_V8BIS_INITIATE ? FSK_V21CH1 : FSK_V21CH2;
    rx_ch = cfg->role == K56FLEX_V8BIS_INITIATE ? FSK_V21CH2 : FSK_V21CH1;
    s->ftx = fsk_tx_init(NULL, &preset_fsk_specs[tx_ch], tx_get_bit, s);
    s->frx = fsk_rx_init(NULL, &preset_fsk_specs[rx_ch], FSK_FRAME_MODE_SYNC, rx_put_bit, s);
    s->hrx = hdlc_rx_init(NULL, false, true, 1, on_frame, s);
    if (!s->ftx || !s->frx || !s->hrx) { k56flex_v8bis_free(s); return NULL; }
    fsk_tx_power(s->ftx, -12.0f);
    /* The responder listens for CRe; the initiator, after its signal, for CRd. */
    detector_tune(s, det_f[cfg->role == K56FLEX_V8BIS_INITIATE ? 1 : 0]);
    if (cfg->role == K56FLEX_V8BIS_INITIATE) {
        s->tone_f1 = CRE1; s->tone_f2 = CRE2; s->tone_total1 = CRE_SEG1; s->tone_total2 = CRE_SEG2;
        state_enter(s, K56V8B_DELAY_TX);
    } else {
        state_enter(s, K56V8B_IDLE_WAIT);
    }
    return s;
}

void k56flex_v8bis_free(k56flex_v8bis_t *s)
{
    if (!s) return;
    if (s->ftx) fsk_tx_free(s->ftx);
    if (s->frx) fsk_rx_free(s->frx);
    if (s->hrx) hdlc_rx_free(s->hrx);
    free(s);
}

static bool detector_active(const k56flex_v8bis_t *s)
{
    return s->state == K56V8B_IDLE_WAIT || s->state == K56V8B_WAIT_TONES;
}

static void detect_window(k56flex_v8bis_t *s, det_win_t *w)
{
    double p[2], n = WIN, frac1, frac2;
    int i;
    for (i = 0; i < 2; ++i)
        p[i] = w->g[i].s1 * w->g[i].s1 + w->g[i].s2 * w->g[i].s2 - w->g[i].coeff * w->g[i].s1 * w->g[i].s2;
    frac1 = w->sumsq > 0 ? 2.0 * p[0] / (n * w->sumsq) : 0;
    frac2 = w->sumsq > 0 ? 2.0 * p[1] / (n * w->sumsq) : 0;
    if (w->sumsq / n > 60.0 * 60.0 && frac1 > 0.15 && frac2 > 0.15 && frac1 + frac2 > 0.6) {
        uint64_t span = (uint64_t) s->hits * HOP + WIN;
        ++s->hits;
        if (span >= detect_samples(s->cfg.detect_ms)) {
            s->hits = 0;
            s->detect_t = s->t - span;
            if (s->cfg.role == K56FLEX_V8BIS_RESPOND && s->state == K56V8B_IDLE_WAIT) {
                state_enter(s, K56V8B_DELAY_TX);
                s->state_t = s->detect_t;     /* the wait runs from the tone onset */
            } else if (s->cfg.role == K56FLEX_V8BIS_INITIATE && s->state == K56V8B_WAIT_TONES) {
                s->next_is_msg = true;
                state_enter(s, K56V8B_DELAY_TX);
                s->state_t = s->detect_t;
            }
        }
    } else {
        s->hits = 0;
    }
    for (i = 0; i < 2; ++i) w->g[i].s1 = w->g[i].s2 = 0;
    w->sumsq = 0;
    w->n = 0;
}

void k56flex_v8bis_rx(k56flex_v8bis_t *s, const int16_t *amp, int len)
{
    int i;
    if (s->state == K56V8B_WAIT_PEER_MSG || s->state == K56V8B_WAIT_ACK)
        fsk_rx(s->frx, amp, len);
    if (!detector_active(s)) return;
    for (i = 0; i < len && detector_active(s); ++i) {
        double x = amp[i];
        for (int j = 0; j < 2; ++j) {
            det_win_t *w = &s->win[j];
            for (int k = 0; k < 2; ++k) {
                double s0 = x + w->g[k].coeff * w->g[k].s1 - w->g[k].s2;
                w->g[k].s2 = w->g[k].s1;
                w->g[k].s1 = s0;
            }
            w->sumsq += x * x;
            /* the clock for onset timing is tx-driven; approximate with it */
            if (++w->n == WIN) detect_window(s, w);
        }
    }
}

static void gen_tones(k56flex_v8bis_t *s, int16_t *amp, int len)
{
    int i;
    for (i = 0; i < len; ++i) {
        double v;
        if (s->tone_pos < s->tone_total1)
            v = TONE_AMP * (sin(s->phase[0]) + sin(s->phase[1]));
        else
            v = 2.0 * TONE_AMP * sin(s->phase[0]);
        amp[i] = (int16_t)lrint(v);
        s->phase[0] += 2.0 * M_PI * (s->tone_pos < s->tone_total1 ? s->tone_f1[0] : s->tone_f2) / RATE;
        s->phase[1] += 2.0 * M_PI * s->tone_f1[1] / RATE;
        ++s->tone_pos;
    }
}

static void begin_tones(k56flex_v8bis_t *s)
{
    if (s->cfg.role == K56FLEX_V8BIS_INITIATE) {
        s->tone_f1 = CRE1; s->tone_f2 = CRE2; s->tone_total1 = CRE_SEG1; s->tone_total2 = CRE_SEG2;
    } else {
        s->tone_f1 = CRD1; s->tone_f2 = CRD2; s->tone_total1 = CRD_SEG1; s->tone_total2 = CRD_SEG2;
    }
    s->tone_pos = 0;
    s->phase[0] = s->phase[1] = 0;
    state_enter(s, K56V8B_TX_TONES);
}

/* Decide what to send after the peer's message, or after the tone exchange. */
static void begin_message(k56flex_v8bis_t *s, k56flex_v8bis_msg_t type)
{
    queue_message(s, type);
    state_enter(s, K56V8B_TX_MSG);
}

void k56flex_v8bis_tx(k56flex_v8bis_t *s, int16_t *amp, int len)
{
    int done = 0;
    memset(amp, 0, sizeof(*amp) * (size_t)len);
    while (done < len) {
        int chunk = len - done;
        switch (s->state) {
        case K56V8B_IDLE_WAIT:
            s->t += (uint64_t)chunk;
            if (ms_since(s, s->state_t) > s->cfg.listen_ms)
                fail(s, K56V8B_NO_CRE);
            done += chunk;
            break;
        case K56V8B_DELAY_TX:
            s->t += (uint64_t)chunk;
            done += chunk;
            if (ms_since(s, s->state_t) >= DELAY_TX_MS) {
                if (s->next_is_msg)
                    begin_message(s, K56FLEX_V8BIS_CL);
                else
                    begin_tones(s);
            }
            break;
        case K56V8B_TX_TONES: {
            int left = s->tone_total1 + s->tone_total2 - s->tone_pos;
            if (chunk > left) chunk = left;
            gen_tones(s, amp + done, chunk);
            s->t += (uint64_t)chunk;
            done += chunk;
            if (s->tone_pos >= s->tone_total1 + s->tone_total2) {
                if (s->cfg.role == K56FLEX_V8BIS_INITIATE) {
                    {
                        static const double crd[2] = {1529.0, 2225.0};
                        detector_tune(s, crd);
                    }
                    state_enter(s, K56V8B_WAIT_TONES);
                } else {
                    fsk_rx_restart(s->frx, &preset_fsk_specs[FSK_V21CH1], FSK_FRAME_MODE_SYNC);
                    hdlc_rx_restart(s->hrx);
                    state_enter(s, K56V8B_WAIT_PEER_MSG);
                }
            }
            break;
        }
        case K56V8B_WAIT_TONES:
            s->t += (uint64_t)chunk;
            done += chunk;
            if (ms_since(s, s->state_t) > 2500u) {
                if (s->cfg.blind) {
                    s->next_is_msg = true;               /* no CRd: send CL regardless */
                    state_enter(s, K56V8B_DELAY_TX);
                } else {
                    fail(s, K56V8B_NO_CRD);
                }
            }
            break;
        case K56V8B_WAIT_PEER_MSG:
            s->t += (uint64_t)chunk;
            done += chunk;
            if (s->peer_len) {
                if (s->cfg.role == K56FLEX_V8BIS_RESPOND) {
                    begin_message(s, s->peer_ok ? K56FLEX_V8BIS_MS : K56FLEX_V8BIS_NAK1);
                    s->have_nak_reply = !s->peer_ok;
                } else {
                    s->sent_reply = true;
                    begin_message(s, s->peer_ok ? K56FLEX_V8BIS_ACK1 : K56FLEX_V8BIS_NAK1);
                    s->ack = s->peer_ok ? 1 : 2;
                    s->have_nak_reply = !s->peer_ok;
                }
            } else if (ms_since(s, s->state_t) > MSG_DEADLINE_MS) {
                fail(s, K56V8B_NO_MESSAGE);
            }
            break;
        case K56V8B_TX_MSG: {
            if (chunk > 80) chunk = 80;
            fsk_tx(s->ftx, amp + done, chunk);
            s->t += (uint64_t)chunk;
            done += chunk;
            if (s->tx_i >= s->tx_n && s->tx_trail >= TRAILER_MARKS) {
                if (s->cfg.role == K56FLEX_V8BIS_RESPOND && !s->have_nak_reply) {
                    fsk_rx_restart(s->frx, &preset_fsk_specs[FSK_V21CH1], FSK_FRAME_MODE_SYNC);
                    hdlc_rx_restart(s->hrx);
                    state_enter(s, K56V8B_WAIT_ACK);
                } else if (s->cfg.role == K56FLEX_V8BIS_INITIATE && !s->sent_reply) {
                    fsk_rx_restart(s->frx, &preset_fsk_specs[FSK_V21CH2], FSK_FRAME_MODE_SYNC);
                    hdlc_rx_restart(s->hrx);
                    state_enter(s, K56V8B_WAIT_PEER_MSG);
                } else {
                    s->result = s->peer_ok ? K56V8B_OK : K56V8B_BAD_PEER;
                    state_enter(s, K56V8B_DONE);
                }
            }
            break;
        }
        case K56V8B_WAIT_ACK:
            s->t += (uint64_t)chunk;
            done += chunk;
            if (s->ack || ms_since(s, s->state_t) > ACK_WINDOW_MS) {
                s->result = K56V8B_OK;
                state_enter(s, K56V8B_DONE);
            }
            break;
        case K56V8B_DONE:
        case K56V8B_FAILED:
            s->t += (uint64_t)chunk;
            done += chunk;
            break;
        }
    }
}

k56flex_v8bis_state_t k56flex_v8bis_state(const k56flex_v8bis_t *s) { return s->state; }
k56flex_v8bis_result_t k56flex_v8bis_result(const k56flex_v8bis_t *s) { return s->result; }
int k56flex_v8bis_ack(const k56flex_v8bis_t *s) { return s->ack; }
unsigned k56flex_v8bis_elapsed_ms(const k56flex_v8bis_t *s) { return (unsigned)(s->last_change * 1000 / RATE); }

const uint8_t *k56flex_v8bis_sent_payload(const k56flex_v8bis_t *s, size_t *len)
{
    if (!s->sent_len) return NULL;
    if (len) *len = s->sent_len;
    return s->sent;
}

const uint8_t *k56flex_v8bis_peer_payload(const k56flex_v8bis_t *s, size_t *len)
{
    if (!s->peer_len) return NULL;
    if (len) *len = s->peer_len;
    return s->peer;
}

const char *k56flex_v8bis_state_name(k56flex_v8bis_state_t st)
{
    static const char *n[] = {"IDLE_WAIT", "DELAY_TX", "TX_TONES", "WAIT_TONES", "WAIT_PEER_MSG",
                              "TX_MSG", "WAIT_ACK", "DONE", "FAILED"};
    return (unsigned)st < sizeof(n) / sizeof(n[0]) ? n[st] : "?";
}

const char *k56flex_v8bis_result_name(k56flex_v8bis_result_t r)
{
    static const char *n[] = {"ok", "no CRe heard", "no CRd heard", "no peer message", "peer message rejected"};
    return (unsigned)r < sizeof(n) / sizeof(n[0]) ? n[r] : "?";
}
