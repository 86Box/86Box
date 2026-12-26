/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Bridge implementation connecting 86Box softmodem emulation to
 *          the in-tree v90modem engine and SpanDSP DTMF/G.711 helpers.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2026 RichardG.
 */
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#    include "src/v90m_compat.h"
typedef DWORD dsp_tid_t;
#    define dsp_self()      GetCurrentThreadId()
#    define dsp_is_self(t)  ((t) == GetCurrentThreadId())
#else
#    include <fcntl.h>
#    include <pthread.h>
#    include <unistd.h>
typedef pthread_t dsp_tid_t;
#    define dsp_self()      pthread_self()
#    define dsp_is_self(t)  pthread_equal((t), pthread_self())
#endif

#include <spandsp.h>

#include "modem_engine.h"
#include "data_interface.h"
#include "v90modem_bridge.h"

#define V90M_MAX_BLOCK 320

static v90m_callbacks_t        g_cbs;
static di_connect_info_cb_t    g_connect_info_cb;
static v250_connect_report_t   g_report;
static v250_ctl_t              g_v250_settings;
static bool                    g_engine_inited;
static int                     g_users;
static bool                    g_call_active;
static bool                    g_connected;
static int                     g_ring_cap;

/* FIFO ticket lock: the pair worker runs flat out, and an unfair mutex would let it
   retake the DSP over and over while the emulation thread waits. Recursive, as the
   callbacks run inside v90m_process_block() and may end the call. */
static pthread_mutex_t g_dsp_mtx  = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_dsp_cond = PTHREAD_COND_INITIALIZER;
static uint32_t        g_dsp_next;
static uint32_t        g_dsp_serving;
static dsp_tid_t       g_dsp_owner; /* valid while g_dsp_depth is not 0 */
static int             g_dsp_depth;

int g_v90m_verbose = 0;

void
v90m_dsp_lock(void)
{
    pthread_mutex_lock(&g_dsp_mtx);
    if (!g_dsp_depth || !dsp_is_self(g_dsp_owner)) {
        uint32_t ticket = g_dsp_next++;

        while (ticket != g_dsp_serving)
            pthread_cond_wait(&g_dsp_cond, &g_dsp_mtx);
        g_dsp_owner = dsp_self();
    }
    g_dsp_depth++;
    pthread_mutex_unlock(&g_dsp_mtx);
}

void
v90m_dsp_unlock(void)
{
    pthread_mutex_lock(&g_dsp_mtx);
    if (!--g_dsp_depth) {
        g_dsp_serving++;
        pthread_cond_broadcast(&g_dsp_cond);
    }
    pthread_mutex_unlock(&g_dsp_mtx);
}

int
v90m_stderr_fprintf(FILE *fp, const char *fmt, ...)
{
    va_list ap;
    int     ret;

    if (fp == stderr && !g_v90m_verbose)
        return 0;
    va_start(ap, fmt);
    ret = vfprintf(fp, fmt, ap);
    va_end(ap);
    return ret;
}

int
v90m_stderr_vfprintf(FILE *fp, const char *fmt, va_list ap)
{
    if (fp == stderr && !g_v90m_verbose)
        return 0;
    return vfprintf(fp, fmt, ap);
}

int
v90m_stderr_fputc(int c, FILE *fp)
{
    if (fp == stderr && !g_v90m_verbose)
        return c;
    return fputc(c, fp);
}

int
v90m_stderr_fputs(const char *s, FILE *fp)
{
    if (fp == stderr && !g_v90m_verbose)
        return 0;
    return fputs(s, fp);
}

int
v90m_stdout_printf(const char *fmt, ...)
{
    va_list ap;
    int     ret;

    if (!g_v90m_verbose)
        return 0;
    va_start(ap, fmt);
    ret = vprintf(fmt, ap);
    va_end(ap);
    return ret;
}

/* fopen() for the vendored sources: a file it creates is only accessible to the user. */
FILE *
v90m_fopen(const char *path, const char *mode)
{
#ifndef _WIN32
    if (mode[0] != 'r') {
        int   flags = O_CREAT | O_CLOEXEC | (strchr(mode, '+') ? O_RDWR : O_WRONLY) | ((mode[0] == 'a') ? O_APPEND : O_TRUNC);
        int   fd    = open(path, flags, 0600);
        FILE *fp;

        if (fd < 0)
            return NULL;
        fp = fdopen(fd, mode);
        if (!fp)
            close(fd);
        return fp;
    }
#endif
    return fopen(path, mode);
}

struct tm *
v90m_gmtime(const time_t *t, struct tm *out)
{
    memset(out, 0, sizeof(*out));
#ifdef _WIN32
    (void) gmtime_s(out, t);
#else
    (void) gmtime_r(t, out);
#endif
    return out;
}

void
v90m_init(int verbose)
{
    if (g_users++)
        return;

    v250_ctl_reset(&g_v250_settings);
    /* Enable V.42 LAPM + V.42bis by default via V.250 defaults. */
    g_connected   = false;
    g_call_active = false;
    memset(&g_report, 0, sizeof(g_report));

    g_v90m_verbose = verbose ? 1 : 0;

    if (!g_engine_inited) {
        v90m_dsp_lock();
        me_set_verbose(g_v90m_verbose);
        me_init();
        v90m_dsp_unlock();
        g_engine_inited = true;
    } else {
        v90m_dsp_lock();
        me_set_verbose(g_v90m_verbose);
        v90m_dsp_unlock();
    }
}

static void
v90m_end_call_locked(void)
{
    if (!g_engine_inited || !g_call_active)
        return;

    g_call_active = false;
    g_connected   = false;
    me_hangup();
    me_flush_diagnostic_captures();
    me_flush_io_schedule();
    me_on_sip_disconnected();
}

bool
v90m_claim(const v90m_callbacks_t *cbs)
{
    if (g_call_active && (g_cbs.priv != cbs->priv))
        return false;
    g_cbs = *cbs;
    return true;
}

void
v90m_destroy(void)
{
    if (--g_users)
        return;

    v90m_dsp_lock();
    if (g_call_active)
        v90m_end_call_locked();

    if (g_engine_inited) {
        me_destroy();
        g_engine_inited = false;
    }
    v90m_dsp_unlock();

    memset(&g_cbs, 0, sizeof(g_cbs));
    g_connect_info_cb = NULL;
    g_connected       = false;
    g_call_active     = false;
}

void
v90m_set_v8bis(bool enabled)
{
    if (!g_engine_inited)
        return;
    v90m_dsp_lock();
    me_set_v8bis(enabled);
    v90m_dsp_unlock();
}

void
v90m_start_call(int law, const char *mode, bool originate)
{
    if (!g_engine_inited)
        return;

    v90m_dsp_lock();
    if (g_call_active)
        v90m_end_call_locked();

    v250_ctl_reset(&g_v250_settings);
    if (mode && strcmp(mode, "v92") == 0) {
        /* Enable V.92 Quick Connect short Phase 1 (+PQC=1) and PCM upstream
           (+PIG=0), and offer V.44 compression with V.42bis fallback
           (+DS44=3,0). */
        g_v250_settings.pqc     = 1;
        g_v250_settings.pig     = 0;
        g_v250_settings.ds44[0] = 3;
    }
    memset(&g_report, 0, sizeof(g_report));
    g_connected = false;

    me_set_law((law == V90M_LAW_ALAW) ? ME_LAW_ALAW : ME_LAW_ULAW);
    if (mode && mode[0])
        me_set_modulation_offer(mode, true);
    else
        me_reset_modulation_offer();

    /* Digital modem (ISP/server side), answering unless a dial comes first. */
    if (originate)
        me_dial("guest");
    /* PCTel's MC'97 driver ignores rate renegotiations on the calls it answers, and
       the retrain that follows ends up slower than the rate we wanted to improve. */
    me_set_v34_fall_forward(!originate);
    me_on_sip_connected();
    g_ring_cap    = me_put_space();
    g_call_active = true;
    v90m_dsp_unlock();
}

void
v90m_end_call(void)
{
    if (!g_engine_inited || !g_call_active)
        return;

    v90m_dsp_lock();
    v90m_end_call_locked();
    v90m_dsp_unlock();
}

void
v90m_process_block(const int16_t *rx_8k, int16_t *tx_8k, int samples, int law)
{
    uint8_t rx_cw[V90M_MAX_BLOCK];
    uint8_t tx_cw[V90M_MAX_BLOCK];
    int     off = 0;

    if (!g_engine_inited || !g_call_active || samples <= 0) {
        if (tx_8k && samples > 0)
            memset(tx_8k, 0, (size_t) samples * sizeof(int16_t));
        return;
    }

    while (off < samples) {
        int chunk = samples - off;
        if (chunk > V90M_MAX_BLOCK)
            chunk = V90M_MAX_BLOCK;

        for (int i = 0; i < chunk; i++) {
            rx_cw[i] = (law == V90M_LAW_ALAW) ? linear_to_alaw(rx_8k[off + i])
                                              : linear_to_ulaw(rx_8k[off + i]);
        }

        v90m_dsp_lock();
        me_rx_g711(rx_cw, chunk);
        me_replay_wait_workers();
        (void) me_tx_g711(tx_cw, chunk);
        me_replay_wait_workers();
        v90m_dsp_unlock();

        for (int i = 0; i < chunk; i++) {
            tx_8k[off + i] = (law == V90M_LAW_ALAW) ? alaw_to_linear(tx_cw[i])
                                                    : ulaw_to_linear(tx_cw[i]);
        }
        off += chunk;
    }
}

int
v90m_put_space(void)
{
    if (!g_engine_inited || !g_call_active || !g_connected)
        return 0;
    return me_put_space();
}

int
v90m_put_used(void)
{
    int space;

    if (!g_engine_inited || !g_call_active || !g_connected || g_ring_cap <= 0)
        return 0;
    space = me_put_space();
    return (space < g_ring_cap) ? (g_ring_cap - space) : 0;
}

int
v90m_put_data(const uint8_t *buf, int len)
{
    if (!g_engine_inited || !g_call_active || !g_connected || !buf || len <= 0)
        return 0;
    return me_put_data(buf, len);
}

bool
v90m_is_connected(void)
{
    return g_call_active && g_connected;
}

bool
v90m_is_hungup(void)
{
    if (!g_engine_inited || !g_call_active)
        return true;
    return me_get_state() == ME_HANGUP || me_get_state() == ME_IDLE;
}

/* ---- v90modem data_interface.h callbacks ---- */

void
di_get_v250_settings(v250_ctl_t *out)
{
    if (out)
        *out = g_v250_settings;
}

void
di_set_connect_info_cb(di_connect_info_cb_t cb)
{
    g_connect_info_cb = cb;
}

void
di_on_connected(int rate)
{
    g_connected = true;
    memset(&g_report, 0, sizeof(g_report));
    if (g_connect_info_cb)
        g_connect_info_cb(rate, &g_report);
    if (!g_report.tx_rate && (!g_report.carrier || (strcmp(g_report.carrier, "V90") != 0 && strcmp(g_report.carrier, "V92") != 0)))
        g_report.tx_rate = rate;
    if (g_cbs.on_connected) {
        int rx_rate = g_report.rx_rate ? g_report.rx_rate : g_report.tx_rate;
        g_cbs.on_connected(g_cbs.priv, rate, g_report.tx_rate, rx_rate,
                           g_report.carrier ? g_report.carrier : "");
    }
}

void
di_on_disconnected(void)
{
    di_on_disconnected_cause("disconnected", -1);
}

void
di_on_disconnected_cause(const char *cause, int originate)
{
    (void) originate;
    g_connected = false;
    if (g_cbs.on_disconnected)
        g_cbs.on_disconnected(g_cbs.priv, cause ? cause : "");
}

void
di_on_call_failed(int sip_status)
{
    (void) sip_status;
    g_connected = false;
    if (g_cbs.on_disconnected)
        g_cbs.on_disconnected(g_cbs.priv, "call failed");
}

int
di_read_data(uint8_t *buf, int max_len)
{
    (void) buf;
    (void) max_len;
    return 0;
}

int
di_write_data(const uint8_t *buf, int len)
{
    if (!g_connected || !buf || len <= 0)
        return len;
    if (g_cbs.on_rx_data)
        g_cbs.on_rx_data(g_cbs.priv, buf, len);
    return len;
}

void di_set_modulation_ops(di_ms_set_cb_t set, di_ms_get_cb_t get, di_ms_reset_cb_t reset) { (void) set; (void) get; (void) reset; }
void di_set_modulation_limits_op(di_ms_limits_cb_t cb) { (void) cb; }
void di_set_link_detail_cb(di_link_detail_cb_t cb) { (void) cb; }
void di_set_break_cb(di_break_cb_t cb) { (void) cb; }
void di_set_loop3_cb(di_loop3_cb_t cb) { (void) cb; }
void di_set_pmhr_cb(di_pmhr_cb_t cb) { (void) cb; }
void di_report_pmhr(int value) { (void) value; }
void di_update_link(const v250_connect_report_t *rep, const char *detail, const char *state) { (void) rep; (void) detail; (void) state; }
void di_on_ring(void) {}
int  di_carrier_loss_delay(void) { return 14; }
int  di_fax_active(void) { return 0; }
int  di_fax_rx(const int16_t *amp, int len) { (void) amp; return len; }
int  di_fax_tx(int16_t *amp, int len) { if (amp && len > 0) memset(amp, 0, (size_t) len * sizeof(int16_t)); return len; }
int  di_fax_v34hdx_profile(int calling, int *source, int *max_rate) { (void) calling; (void) source; (void) max_rate; return 0; }
void di_fax_v34hdx_set_channel(int mode) { (void) mode; }
int  di_fax_v34hdx_get_request(int *rate) { (void) rate; return 0; }
int  di_fax_v34hdx_start_control(int primary_bit_rate) { (void) primary_bit_rate; return -1; }
void di_fax_v34hdx_advance(int samples) { (void) samples; }
int  di_fax_v34hdx_get_bit(void) { return 1; }
void di_fax_v34hdx_put_bit(int bit) { (void) bit; }
int  di_fax_v34hdx_get_mode(void) { return 0; }

/* ---- SpanDSP DTMF receiver wrapper ---- */

struct v90m_dtmf_t {
    dtmf_rx_state_t *rx;
    v90m_dtmf_cb_t   cb;
    void            *priv;
};

static void
v90m_dtmf_digits_cb(void *user_data, const char *digits, int len)
{
    v90m_dtmf_t *dtmf = (v90m_dtmf_t *) user_data;
    if (dtmf && dtmf->cb && digits && len > 0)
        dtmf->cb(dtmf->priv, digits, len);
}

v90m_dtmf_t *
v90m_dtmf_create(v90m_dtmf_cb_t cb, void *priv)
{
    v90m_dtmf_t *dtmf = (v90m_dtmf_t *) calloc(1, sizeof(v90m_dtmf_t));
    if (!dtmf)
        return NULL;

    dtmf->cb   = cb;
    dtmf->priv = priv;
    dtmf->rx   = dtmf_rx_init(NULL, v90m_dtmf_digits_cb, dtmf);
    if (!dtmf->rx) {
        free(dtmf);
        return NULL;
    }
    return dtmf;
}

void
v90m_dtmf_destroy(v90m_dtmf_t *dtmf)
{
    if (!dtmf)
        return;
    if (dtmf->rx)
        dtmf_rx_free(dtmf->rx);
    free(dtmf);
}

void
v90m_dtmf_reset(v90m_dtmf_t *dtmf)
{
    if (!dtmf || !dtmf->rx)
        return;
    dtmf_rx_init(dtmf->rx, v90m_dtmf_digits_cb, dtmf);
}

void
v90m_dtmf_rx(v90m_dtmf_t *dtmf, const int16_t *amp, int samples)
{
    if (!dtmf || !dtmf->rx || !amp || samples <= 0)
        return;
    dtmf_rx(dtmf->rx, amp, samples);
}

int
v90m_dtmf_active(v90m_dtmf_t *dtmf)
{
    if (!dtmf || !dtmf->rx)
        return 0;
    return dtmf_rx_status(dtmf->rx);
}
