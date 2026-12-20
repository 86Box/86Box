/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Back-to-back v90modem pair engine running on a separate worker
 *          thread to synthesize real handshake audio for serial modems.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2026 RichardG.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#    include "src/v90m_compat.h"
#else
#    include <pthread.h>
#endif

#if defined(_MSC_VER)
#    include <intrin.h>
typedef volatile LONG v90m_atomic_u32_t;
static inline uint32_t
v90m_aload_acq(const v90m_atomic_u32_t *p)
{
    LONG v = *p;
    _ReadWriteBarrier();
    return (uint32_t) v;
}
static inline uint32_t
v90m_aload_rlx(const v90m_atomic_u32_t *p)
{
    return (uint32_t) (*p);
}
static inline void
v90m_astore_rel(v90m_atomic_u32_t *p, uint32_t v)
{
    _ReadWriteBarrier();
    *p = (LONG) v;
}
static inline void
v90m_astore_rlx(v90m_atomic_u32_t *p, uint32_t v)
{
    *p = (LONG) v;
}
#else
typedef uint32_t v90m_atomic_u32_t;
static inline uint32_t
v90m_aload_acq(const v90m_atomic_u32_t *p)
{
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}
static inline uint32_t
v90m_aload_rlx(const v90m_atomic_u32_t *p)
{
    return __atomic_load_n(p, __ATOMIC_RELAXED);
}
static inline void
v90m_astore_rel(v90m_atomic_u32_t *p, uint32_t v)
{
    __atomic_store_n(p, v, __ATOMIC_RELEASE);
}
static inline void
v90m_astore_rlx(v90m_atomic_u32_t *p, uint32_t v)
{
    __atomic_store_n(p, v, __ATOMIC_RELAXED);
}
#endif

#include <spandsp.h>

#include "src/v250_ctl.h"
#include "src/modem_engine.h"
#include "src/data_interface.h"
#include "v90modem_bridge.h"
#include "v90modem_pair.h"

/* Prototypes for the prefixed caller (p0) and answerer (p1) modem_engine instances. */
#define DECLARE_PEER_ME(px)                                                     \
    void me_##px##_init(void);                                                  \
    void me_##px##_destroy(void);                                               \
    void me_##px##_dial(const char *uri);                                       \
    void me_##px##_hangup(void);                                                \
    int  me_##px##_set_modulation_limits(const char *mode, bool automode,       \
                                         int min_tx, int max_tx,                \
                                         int min_rx, int max_rx);               \
    void me_##px##_rx_g711(const uint8_t *codewords, int count);                \
    int  me_##px##_tx_g711(uint8_t *codewords, int count);                      \
    void me_##px##_replay_wait_workers(void);                                   \
    void me_##px##_on_sip_connected(void);                                      \
    void me_##px##_on_sip_disconnected(void);                                   \
    void me_##px##_set_law(me_law_t law);                                       \
    void me_##px##_set_v8bis(bool enabled);                                     \
    void me_##px##_set_v8_ci(bool enabled);                                     \
    void me_##px##_set_v90_analogue_role(bool analogue);                        \
    void me_##px##_set_verbose(int verbose);

DECLARE_PEER_ME(p0)
DECLARE_PEER_ME(p1)

#define V90M_PAIR_BLOCK_8K      160         /* 20 ms at 8000 Hz */
/* 32.8 s at 8000 Hz (power of 2). A whole handshake fits: K56flex has a stretch of over two
   seconds that costs about as much as real time, which a slow host must get ahead of. */
#define V90M_PAIR_RING_FRAMES   262144
#define V90M_PAIR_RING_MASK     (V90M_PAIR_RING_FRAMES - 1)
#define V90M_PAIR_HIGH_WATER    (V90M_PAIR_RING_FRAMES - V90M_PAIR_BLOCK_8K)
#define V90M_PAIR_LOW_WATER     (V90M_PAIR_RING_FRAMES / 2)
#define V90M_PAIR_MAX_SAMPLES   (45 * 8000) /* 45 s safety cap */
#define V90M_PAIR_PCM_UP_BPS    48000       /* V.92 PCM upstream */
#define V90M_PAIR_TAIL_SAMPLES  (500 * 8)   /* 500 ms post-CD tail */

typedef struct {
    v250_ctl_t            v250;
    di_connect_info_cb_t  info_cb;
    v250_connect_report_t report;
    bool                  connected;
    bool                  disconnected;
    int                   rate;
} peer_di_state_t;

static peer_di_state_t g_peer_di[2];

#define DEFINE_PEER_DI(px, idx)                                                                               \
    void di_##px##_get_v250_settings(v250_ctl_t *out)                                                         \
    {                                                                                                         \
        if (out)                                                                                              \
            *out = g_peer_di[idx].v250;                                                                       \
    }                                                                                                         \
    void di_##px##_set_connect_info_cb(di_connect_info_cb_t cb) { g_peer_di[idx].info_cb = cb; }              \
    void di_##px##_on_connected(int rate)                                                                     \
    {                                                                                                         \
        g_peer_di[idx].connected = true;                                                                      \
        g_peer_di[idx].rate      = rate;                                                                      \
        memset(&g_peer_di[idx].report, 0, sizeof(g_peer_di[idx].report));                                     \
        if (g_peer_di[idx].info_cb)                                                                           \
            g_peer_di[idx].info_cb(rate, &g_peer_di[idx].report);                                             \
    }                                                                                                         \
    void di_##px##_on_disconnected(void) { g_peer_di[idx].disconnected = true; }                              \
    void di_##px##_on_disconnected_cause(const char *cause, int originate)                                    \
    {                                                                                                         \
        (void) cause;                                                                                         \
        (void) originate;                                                                                     \
        g_peer_di[idx].disconnected = true;                                                                   \
    }                                                                                                         \
    void di_##px##_on_call_failed(int sip_status)                                                             \
    {                                                                                                         \
        (void) sip_status;                                                                                    \
        g_peer_di[idx].disconnected = true;                                                                   \
    }                                                                                                         \
    int  di_##px##_read_data(uint8_t *buf, int max_len) { (void) buf; (void) max_len; return 0; }             \
    int  di_##px##_write_data(const uint8_t *buf, int len) { (void) buf; return len; }                        \
    void di_##px##_set_modulation_ops(di_ms_set_cb_t a, di_ms_get_cb_t b, di_ms_reset_cb_t c)                 \
    {                                                                                                         \
        (void) a; (void) b; (void) c;                                                                         \
    }                                                                                                         \
    void di_##px##_set_modulation_limits_op(di_ms_limits_cb_t cb) { (void) cb; }                              \
    void di_##px##_set_link_detail_cb(di_link_detail_cb_t cb) { (void) cb; }                                  \
    void di_##px##_set_break_cb(di_break_cb_t cb) { (void) cb; }                                              \
    void di_##px##_set_loop3_cb(di_loop3_cb_t cb) { (void) cb; }                                              \
    void di_##px##_set_pmhr_cb(di_pmhr_cb_t cb) { (void) cb; }                                                \
    void di_##px##_report_pmhr(int v) { (void) v; }                                                           \
    void di_##px##_update_link(const v250_connect_report_t *r, const char *d, const char *s)                  \
    {                                                                                                         \
        (void) r; (void) d; (void) s;                                                                         \
    }                                                                                                         \
    void di_##px##_on_ring(void) {}                                                                           \
    int  di_##px##_carrier_loss_delay(void) { return 14; }                                                    \
    int  di_##px##_fax_active(void) { return 0; }                                                             \
    int  di_##px##_fax_rx(const int16_t *amp, int len) { (void) amp; return len; }                            \
    int  di_##px##_fax_tx(int16_t *amp, int len)                                                              \
    {                                                                                                         \
        if (amp && len > 0)                                                                                   \
            memset(amp, 0, (size_t) len * sizeof(int16_t));                                                   \
        return len;                                                                                           \
    }                                                                                                         \
    int  di_##px##_fax_v34hdx_profile(int c, int *s, int *m) { (void) c; (void) s; (void) m; return 0; }      \
    void di_##px##_fax_v34hdx_set_channel(int m) { (void) m; }                                                \
    int  di_##px##_fax_v34hdx_get_request(int *r) { (void) r; return 0; }                                     \
    int  di_##px##_fax_v34hdx_start_control(int b) { (void) b; return -1; }                                   \
    void di_##px##_fax_v34hdx_advance(int s) { (void) s; }                                                    \
    int  di_##px##_fax_v34hdx_get_bit(void) { return 1; }                                                     \
    void di_##px##_fax_v34hdx_put_bit(int b) { (void) b; }                                                    \
    int  di_##px##_fax_v34hdx_get_mode(void) { return 0; }

DEFINE_PEER_DI(p0, 0)
DEFINE_PEER_DI(p1, 1)

/* ---- Worker state & lock-free SPSC stereo PCM ring ---- */

static pthread_mutex_t g_pair_mtx  = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_pair_cond = PTHREAD_COND_INITIALIZER;
static pthread_t       g_pair_thread;
static bool            g_pair_thread_started = false;
static bool            g_pair_shutdown       = false;
static bool            g_pair_engines_inited = false;

/* Command/session state (protected by g_pair_mtx; read-side mirrors are atomic). */
static v90m_atomic_u32_t g_pair_gen         = 0;
static v90m_atomic_u32_t g_pair_active_gen  = 0;
static v90m_atomic_u32_t g_pair_ring_rd     = 0;
static v90m_atomic_u32_t g_pair_ring_wr     = 0;
static v90m_atomic_u32_t g_pair_cd_sample   = 0; /* 0 = not yet reached; 1-based sample index once reached */
static v90m_atomic_u32_t g_pair_rate        = 0;
static v90m_atomic_u32_t g_pair_prod_done   = 1;
static v90m_atomic_u32_t g_pair_wake_armed  = 0;

static int16_t         g_pair_ring_c[V90M_PAIR_RING_FRAMES];
static int16_t         g_pair_ring_a[V90M_PAIR_RING_FRAMES];

static uint32_t        g_req_gen   = 0;
static bool            g_req_start = false;
static bool            g_req_stop  = false;
static char            g_req_mode[16];
static int             g_req_law   = V90M_LAW_ULAW;
static bool            g_req_v8bis = false;
static bool            g_req_quick = false;
static int             g_req_max_down = 0;
static int             g_req_max_up   = 0;

static void
pair_end_calls_locked_dsp(bool *call_active)
{
    if (!*call_active)
        return;
    *call_active = false;
    v90m_dsp_lock();
    me_p0_hangup();
    me_p0_on_sip_disconnected();
    me_p1_hangup();
    me_p1_on_sip_disconnected();
    v90m_dsp_unlock();
}

static void *
pair_worker_main(void *arg)
{
    bool    call_active = false;
    uint8_t c_prev[V90M_PAIR_BLOCK_8K];
    uint8_t a_prev[V90M_PAIR_BLOCK_8K];
    uint8_t c_tx[V90M_PAIR_BLOCK_8K];
    uint8_t a_tx[V90M_PAIR_BLOCK_8K];
    int     cur_law        = V90M_LAW_ULAW;
    uint32_t produced      = 0;
    uint32_t cd_at         = 0;

    (void) arg;

    v90m_dsp_lock();
    if (!g_pair_engines_inited) {
        me_p0_set_verbose(g_v90m_verbose);
        me_p1_set_verbose(g_v90m_verbose);
        me_p0_init();
        me_p1_init();
        g_pair_engines_inited = true;
    }
    v90m_dsp_unlock();

    for (;;) {
        bool     do_start = false;
        bool     do_stop  = false;
        bool     do_exit  = false;
        uint32_t new_gen  = 0;
        char     new_mode[16];
        int      new_law   = V90M_LAW_ULAW;
        bool     new_v8bis = false;
        bool     new_quick = false;
        int      new_max_down = 0;
        int      new_max_up   = 0;

        pthread_mutex_lock(&g_pair_mtx);
        for (;;) {
            if (g_pair_shutdown) {
                do_exit = true;
                break;
            }
            if (g_req_start) {
                do_start    = true;
                g_req_start = false;
                g_req_stop  = false;
                new_gen     = g_req_gen;
                snprintf(new_mode, sizeof(new_mode), "%s", g_req_mode);
                new_law   = g_req_law;
                new_v8bis = g_req_v8bis;
                new_quick = g_req_quick;
                new_max_down = g_req_max_down;
                new_max_up   = g_req_max_up;
                break;
            }
            if (g_req_stop) {
                do_stop    = true;
                g_req_stop = false;
                break;
            }
            if (call_active) {
                uint32_t wr       = v90m_aload_rlx(&g_pair_ring_wr);
                uint32_t rd       = v90m_aload_acq(&g_pair_ring_rd);
                uint32_t buffered = wr - rd;
                if (buffered < V90M_PAIR_HIGH_WATER)
                    break;
            }
            v90m_astore_rel(&g_pair_wake_armed, 1);
            pthread_cond_wait(&g_pair_cond, &g_pair_mtx);
            v90m_astore_rlx(&g_pair_wake_armed, 0);
        }
        pthread_mutex_unlock(&g_pair_mtx);

        if (do_exit) {
            pair_end_calls_locked_dsp(&call_active);
            break;
        }

        if (do_stop) {
            pair_end_calls_locked_dsp(&call_active);
            v90m_astore_rel(&g_pair_prod_done, 1);
            continue;
        }

        if (do_start) {
            uint8_t idle_cw;

            pair_end_calls_locked_dsp(&call_active);

            cur_law  = (new_law == V90M_LAW_ALAW) ? V90M_LAW_ALAW : V90M_LAW_ULAW;
            produced = 0;
            cd_at    = 0;

            memset(g_peer_di, 0, sizeof(g_peer_di));
            v250_ctl_reset(&g_peer_di[0].v250);
            v250_ctl_reset(&g_peer_di[1].v250);
            if (strcmp(new_mode, "v92") == 0) {
                /* Quick Connect shortens Phases 1 and 2 (+PQC=0, 3 turns it off). V.44 (+DS44=3)
                   is always on between our two v90modem peers, and so is PCM upstream (+PIG=0)
                   unless the upstream is limited, which only works with a V.34 upstream. */
                int pig = (new_max_up > 0) && (new_max_up < V90M_PAIR_PCM_UP_BPS);

                g_peer_di[0].v250.pqc     = new_quick ? 0 : 3;
                g_peer_di[1].v250.pqc     = new_quick ? 0 : 3;
                g_peer_di[0].v250.ds44[0] = 3;
                g_peer_di[1].v250.ds44[0] = 3;
                g_peer_di[0].v250.pig     = pig;
                g_peer_di[1].v250.pig     = pig;
            }

            idle_cw = (cur_law == V90M_LAW_ALAW) ? linear_to_alaw(0) : linear_to_ulaw(0);
            memset(c_prev, idle_cw, sizeof(c_prev));
            memset(a_prev, idle_cw, sizeof(a_prev));

            v90m_dsp_lock();
            me_p0_set_verbose(g_v90m_verbose);
            me_p1_set_verbose(g_v90m_verbose);
            me_p0_set_law((cur_law == V90M_LAW_ALAW) ? ME_LAW_ALAW : ME_LAW_ULAW);
            me_p1_set_law((cur_law == V90M_LAW_ALAW) ? ME_LAW_ALAW : ME_LAW_ULAW);
            me_p0_set_v90_analogue_role(true);
            me_p1_set_v90_analogue_role(false);
            me_p0_set_v8bis(new_v8bis);
            /* No CI: it would start with the answer tone and briefly talk over it. The caller
               waits for ANSam and answers it with CM, as it does after V.8bis. */
            me_p0_set_v8_ci(false);
            me_p1_set_v8bis(new_v8bis);
            /* The caller receives downstream, the answerer sends it. */
            me_p0_set_modulation_limits(new_mode, true, 0, new_max_up, 0, new_max_down);
            me_p1_set_modulation_limits(new_mode, true, 0, new_max_down, 0, new_max_up);

            /* Caller (p0) originates; answerer (p1) answers. */
            me_p0_dial("peer");
            me_p0_on_sip_connected();
            me_p1_on_sip_connected();
            v90m_dsp_unlock();

            v90m_astore_rlx(&g_pair_ring_rd, 0);
            v90m_astore_rlx(&g_pair_ring_wr, 0);
            v90m_astore_rlx(&g_pair_cd_sample, 0);
            v90m_astore_rlx(&g_pair_rate, 0);
            v90m_astore_rlx(&g_pair_prod_done, 0);
            v90m_astore_rel(&g_pair_active_gen, new_gen);
            call_active = true;
        }

        if (!call_active)
            continue;

        /* Step one 20 ms G.711 block on both instances in lockstep. */
        v90m_dsp_lock();
        me_p0_rx_g711(a_prev, V90M_PAIR_BLOCK_8K);
        me_p0_replay_wait_workers();
        (void) me_p0_tx_g711(c_tx, V90M_PAIR_BLOCK_8K);
        me_p0_replay_wait_workers();
        v90m_dsp_unlock();

        v90m_dsp_lock();
        me_p1_rx_g711(c_prev, V90M_PAIR_BLOCK_8K);
        me_p1_replay_wait_workers();
        (void) me_p1_tx_g711(a_tx, V90M_PAIR_BLOCK_8K);
        me_p1_replay_wait_workers();
        v90m_dsp_unlock();

        memcpy(c_prev, c_tx, V90M_PAIR_BLOCK_8K);
        memcpy(a_prev, a_tx, V90M_PAIR_BLOCK_8K);

        /* Push 160 stereo frames into the SPSC ring. */
        {
            uint32_t wr = v90m_aload_rlx(&g_pair_ring_wr);
            for (int i = 0; i < V90M_PAIR_BLOCK_8K; i++) {
                uint32_t slot       = (wr + (uint32_t) i) & V90M_PAIR_RING_MASK;
                g_pair_ring_c[slot] = (cur_law == V90M_LAW_ALAW) ? alaw_to_linear(c_tx[i])
                                                                 : ulaw_to_linear(c_tx[i]);
                g_pair_ring_a[slot] = (cur_law == V90M_LAW_ALAW) ? alaw_to_linear(a_tx[i])
                                                                 : ulaw_to_linear(a_tx[i]);
            }
            v90m_astore_rel(&g_pair_ring_wr, wr + V90M_PAIR_BLOCK_8K);
        }
        produced += V90M_PAIR_BLOCK_8K;

        if (!cd_at) {
            bool both_conn = g_peer_di[0].connected && g_peer_di[1].connected;
            bool either_dc = g_peer_di[0].disconnected || g_peer_di[1].disconnected;

            if (both_conn || either_dc || produced >= V90M_PAIR_MAX_SAMPLES) {
                int rate = g_peer_di[1].rate ? g_peer_di[1].rate : g_peer_di[0].rate;
                cd_at    = produced;
                v90m_astore_rlx(&g_pair_rate, (uint32_t) (rate > 0 ? rate : 0));
                v90m_astore_rel(&g_pair_cd_sample, cd_at);
            }
        }

        if (cd_at && produced >= cd_at + V90M_PAIR_TAIL_SAMPLES) {
            pair_end_calls_locked_dsp(&call_active);
            v90m_astore_rel(&g_pair_prod_done, 1);
        }
    }

    v90m_dsp_lock();
    if (g_pair_engines_inited) {
        me_p0_destroy();
        me_p1_destroy();
        g_pair_engines_inited = false;
    }
    v90m_dsp_unlock();

    return NULL;
}

static void
pair_ensure_thread_locked(void)
{
    if (g_pair_thread_started)
        return;
    g_pair_shutdown = false;
    if (pthread_create(&g_pair_thread, NULL, pair_worker_main, NULL) == 0)
        g_pair_thread_started = true;
}

uint32_t
v90m_pair_start(const char *mode, int law, bool v8bis, bool quick, int max_down, int max_up)
{
    uint32_t gen;

    if (!mode || !mode[0])
        mode = "v90";

    pthread_mutex_lock(&g_pair_mtx);
    pair_ensure_thread_locked();
    if (!g_pair_thread_started) {
        pthread_mutex_unlock(&g_pair_mtx);
        return 0;
    }
    gen = v90m_aload_rlx(&g_pair_gen) + 1;
    if (gen == 0)
        gen = 1;
    v90m_astore_rel(&g_pair_gen, gen);
    /* The consumer stops reading until the worker publishes the new session. */
    v90m_astore_rel(&g_pair_active_gen, 0);

    g_req_gen   = gen;
    g_req_law   = law;
    g_req_v8bis = v8bis;
    g_req_quick = quick;
    g_req_max_down = max_down;
    g_req_max_up   = max_up;
    snprintf(g_req_mode, sizeof(g_req_mode), "%s", mode);
    g_req_start = true;
    g_req_stop  = false;
    pthread_cond_signal(&g_pair_cond);
    pthread_mutex_unlock(&g_pair_mtx);

    return gen;
}

void
v90m_pair_stop(uint32_t gen)
{
    pthread_mutex_lock(&g_pair_mtx);
    if (g_pair_thread_started
        && (gen == 0 || v90m_aload_rlx(&g_pair_gen) == gen)) {
        /* Advance gen so consumer immediately stops reading old audio. */
        uint32_t next = v90m_aload_rlx(&g_pair_gen) + 1;
        if (next == 0)
            next = 1;
        v90m_astore_rel(&g_pair_gen, next);
        v90m_astore_rel(&g_pair_active_gen, 0);
        g_req_start = false;
        g_req_stop  = true;
        pthread_cond_signal(&g_pair_cond);
    }
    pthread_mutex_unlock(&g_pair_mtx);
}

bool
v90m_pair_pop_sample(uint32_t gen, int16_t *caller_out, int16_t *answerer_out)
{
    uint32_t rd;
    uint32_t wr;
    uint32_t slot;

    if (!gen || v90m_aload_acq(&g_pair_active_gen) != gen)
        return false;

    rd = v90m_aload_rlx(&g_pair_ring_rd);
    wr = v90m_aload_acq(&g_pair_ring_wr);
    if (rd == wr) {
        if (v90m_aload_acq(&g_pair_wake_armed)) {
            pthread_mutex_lock(&g_pair_mtx);
            pthread_cond_signal(&g_pair_cond);
            pthread_mutex_unlock(&g_pair_mtx);
        }
        return false;
    }

    slot = rd & V90M_PAIR_RING_MASK;
    if (caller_out)
        *caller_out = g_pair_ring_c[slot];
    if (answerer_out)
        *answerer_out = g_pair_ring_a[slot];

    rd++;
    v90m_astore_rel(&g_pair_ring_rd, rd);

    if ((wr - rd) < V90M_PAIR_LOW_WATER
        && v90m_aload_acq(&g_pair_wake_armed)) {
        pthread_mutex_lock(&g_pair_mtx);
        pthread_cond_signal(&g_pair_cond);
        pthread_mutex_unlock(&g_pair_mtx);
    }

    return true;
}

bool
v90m_pair_status(uint32_t gen, bool *connected_out, bool *finished_out, int *rate_out)
{
    bool     conn = false;
    bool     fin  = false;
    int      rate = 0;
    uint32_t active;

    active = v90m_aload_acq(&g_pair_active_gen);
    if (gen && active == gen) {
        uint32_t rd    = v90m_aload_acq(&g_pair_ring_rd);
        uint32_t wr    = v90m_aload_acq(&g_pair_ring_wr);
        uint32_t cd_at = v90m_aload_acq(&g_pair_cd_sample);
        bool     done  = v90m_aload_acq(&g_pair_prod_done) != 0;

        if (cd_at && rd >= cd_at)
            conn = true;
        if (done && rd == wr)
            fin = true;
        rate = (int) v90m_aload_rlx(&g_pair_rate);
    }

    if (connected_out)
        *connected_out = conn;
    if (finished_out)
        *finished_out = fin;
    if (rate_out)
        *rate_out = rate;

    /* False once another start or a stop has taken over the pair. */
    return gen && v90m_aload_acq(&g_pair_gen) == gen;
}

void
v90m_pair_shutdown(void)
{
    pthread_t th;
    bool      had_thread;

    pthread_mutex_lock(&g_pair_mtx);
    had_thread = g_pair_thread_started;
    if (had_thread) {
        g_pair_shutdown = true;
        g_req_start     = false;
        g_req_stop      = false;
        th              = g_pair_thread;
        v90m_astore_rel(&g_pair_active_gen, 0);
        pthread_cond_signal(&g_pair_cond);
    }
    pthread_mutex_unlock(&g_pair_mtx);

    if (had_thread) {
        pthread_join(th, NULL);
        pthread_mutex_lock(&g_pair_mtx);
        g_pair_thread_started = false;
        g_pair_shutdown       = false;
        pthread_mutex_unlock(&g_pair_mtx);
    }
}
