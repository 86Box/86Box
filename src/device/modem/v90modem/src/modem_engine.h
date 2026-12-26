/*
 * modem_engine.h — V.90 modem state machine
 *
 * Implements the digital (server/ISP) side of V.90:
 *   - Downstream: PCM codeword injection per ITU-T V.90 §5
 *   - Upstream:   V.22bis demodulation via SpanDSP (V.34 placeholder)
 *   - Handshake:  V.8 capability exchange via SpanDSP
 *
 * The modem engine is the core of the gateway. It bridges:
 *   data_interface (PTY/AT side) ←→ sip_modem (SIP/RTP side)
 *
 * Thread safety: me_rx_audio/me_tx_audio run in the PJSIP media thread;
 * me_put_data/me_get_data/me_dial/me_answer/me_hangup may run in other
 * threads. A mutex protects the shared state.
 */

#ifndef MODEM_ENGINE_H
#define MODEM_ENGINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Modem state machine states */
typedef enum {
    ME_IDLE,         /* Waiting for ATD or incoming call */
    ME_DIALING,      /* Outgoing SIP call in progress (pre-audio) */
    ME_V8,           /* V.8 capability exchange (audio active) */
    ME_TRAINING,     /* V.34 / V.22bis training sequences */
    ME_DATA,         /* Data mode: V.34 duplex or V.22bis fallback */
    ME_HANGUP        /* Call tear-down in progress */
} me_state_t;

/* Negotiated modulation after V.8 */
typedef enum {
    ME_MOD_NONE,
    ME_MOD_V91,      /* Symmetric digital PCM modem over raw G.711 */
    ME_MOD_V90,      /* V.90 downstream PCM + V.34 upstream (future) */
    ME_MOD_V34,      /* Full V.34 duplex (up to 33.6 kbps) */
    ME_MOD_V22BIS,   /* Full V.22bis duplex (fallback) */
    ME_MOD_X2,      /* Proprietary digital-side asymmetric/symmetric x2 */
    ME_MOD_V32BIS,  /* V.32bis/V.32 duplex, 4800-14400 bit/s */
    ME_MOD_CLEAR,   /* the DS0 as a bit pipe, no V.8: clear channel, V.120 or V.110 */
    ME_MOD_V21,     /* V.21 duplex 300 bit/s FSK */
    ME_MOD_BELL103, /* Bell 103 duplex 300 bit/s FSK, the V.21 path's other presets */
    ME_MOD_V23      /* V.23 mode 2: 1200 bit/s forward, 75 bit/s backward FSK */
} me_modulation_t;

/* G.711 encoding law for the RTP stream */
typedef enum {
    ME_LAW_ULAW = 0,  /* G.711 µ-law (PCMU, payload type 0) — North America/Japan */
    ME_LAW_ALAW = 1   /* G.711 A-law (PCMA, payload type 8) — Europe/international */
} me_law_t;

typedef struct {
    char rx_signal[64], tx_signal[64];
    int rx_baud, tx_baud;
    float rx_carrier, tx_carrier;
    int rx_pcm, tx_pcm;
    int data_ready;
    me_state_t state;
    me_modulation_t modulation;
    me_law_t law;
    int calling_party;
    int v34_rx_stage;
    int v34_tx_stage;
    int v90_bridge_rx_stage;
    int v90_bridge_tx_stage;
    int v90_bridge_rx_event;
    int v90_phase3_started;
    int v90_phase3_s_events;
    int v90_dil_valid;
    uint64_t v90_cp_input_bits;
    uint32_t v90_cp_valid_frames;
    uint32_t v90_cp_rejected_frames;
    int v92_active;
    int v92_trn2u_active;
    uint64_t v92_trn2u_symbols;
    uint32_t v92_trn2u_longest_ones;
    uint64_t v92_cp_input_bits;
    uint32_t v92_cp_valid_frames;
    uint32_t v92_cp_rejected_frames;
    uint64_t phase_elapsed_ms;
    uint64_t g711_rx_octets;
    uint64_t g711_tx_octets;
    uint64_t g711_raw_v90_tx_octets;
    uint64_t g711_linear_tx_octets;
} me_diag_snapshot_t;

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

/* Initialise the modem engine (call once at startup). */
void me_init(void);

/* Tear down the modem engine (call on exit). */
void me_destroy(void);

/* ------------------------------------------------------------------ */
/* Control — called from data_interface AT command callbacks           */
/* ------------------------------------------------------------------ */

/*
 * Initiate an outgoing SIP call.
 * sip_uri: SIP URI string, e.g. "sip:1234@192.168.1.1"
 * The function is asynchronous; SIP setup happens via sip_modem.c.
 */
void me_dial(const char *sip_uri);
/* True when the offer is CLEAR, V.110 or V.120: the DS0 is a bit pipe. */
bool me_offer_is_digital_bearer(void);

/* Answer an incoming call (received via SIP). */
void me_answer(void);

/* Hang up the current call. */
void me_hangup(void);

/*
 * V.8 modulation offer for subsequent calls -- what AT+MS (V.250 6.4.1)
 * drives, through data_interface.c.  mode is one of "v22", "v34", "v90",
 * "v92", "v91", "k56", "x2", "x2-symm", "clear", "clear56", "v120", "v120-56", or
 * "auto" (= the v90 default); the same names ME_MODE takes.  "k56" needs
 * automode (K56flex V.8bis, then V.8 to V.90).  The clear and v120 modes
 * skip V.8 altogether and use the DS0 as a bit pipe (clear_channel.h); both
 * ends must be set alike, as with an ISDN bearer.
 * automode false restricts CM/JM to the named family (no V.22 fallback bit;
 * V.90/V.92 still carry V.34, which their upstream needs).  The change takes
 * effect at the next call's V.8 and never alters a call in progress.
 * Returns 0, or -1 for an unknown mode.
 *
 * ME_MODE / --mode set the power-on default, which
 * me_reset_modulation_offer() (ATZ, AT&F) restores.
 */
int  me_set_modulation_offer(const char *mode, bool automode);
/* Is mode a name --mode / ME_MODE accepts?  Checks the name only, with
 * automode on; changes no state. */
bool me_mode_name_valid(const char *mode);
/* The same, with V.250 6.4.1 +MS rate bounds in bit/s from this modem's
 * side (0 = none).  -1 when no modulation of the offer can connect inside
 * them.  They bound the next call's V.8 offer, the V.22bis/V.32bis rates,
 * the V.34 MP rates and mask and the V.90 Jd downstream mask, and a call
 * that settles outside them anyway is hung up rather than reported. */
int  me_set_modulation_limits(const char *mode, bool automode,
                              int min_tx, int max_tx, int min_rx, int max_rx);
void me_get_modulation_offer(char *mode, size_t len, bool *automode);
void me_reset_modulation_offer(void);
/* The CM/JM modulations the next call will offer, as V8_MOD_* bits. */
int  me_modulation_offer_bits(void);
/* The whole next-call offer as text: "V90|V34|V22", with "+V91" when V.91 is
 * in V.8's PCM availability and "+K56" when K56flex V.8bis runs first.
 * Env overrides (ME_K56FLEX, ME_V8_ADVERTISE_V91) are included. */
void me_modulation_offer_describe(char *buf, size_t len);

/* ------------------------------------------------------------------ */
/* Audio I/O — called from sip_modem.c media port (PJSIP thread)      */
/* ------------------------------------------------------------------ */

/*
 * Receive audio from the network (upstream modem signal → data).
 * amp: linear 16-bit PCM samples at 8000 Hz, len = samples in buffer.
 */
void me_rx_audio(const int16_t *amp, int len);

/*
 * Generate audio to send to the network (data → downstream PCM signal).
 * amp: output buffer to fill, len = samples to generate.
 */
void me_tx_audio(int16_t *amp, int len);

/*
 * Receive and transmit octet-transparent G.711 media. These are the preferred
 * live PJMEDIA entry points when the negotiated codec is PCMU or PCMA.
 */
void me_rx_g711(const uint8_t *codewords, int count);
/*
 * The analogue role's downstream, at 16 kHz -- two samples per DS0 interval.
 *
 * A caller with an analogue bearer of its own (the HSF coupler) passes the
 * stream here BEFORE it decimates for me_rx_audio(): the V.90 downstream can
 * only be recovered from T/2 samples, and doing it here rather than in the
 * caller keeps the equaliser in the modem where it can be tested.  Harmless on
 * any other call -- it returns unless the analogue role is running Phase 3.
 */
void me_rx_v90a_16k(const int16_t *amp, int len);
int  me_tx_g711(uint8_t *codewords, int count);

/* Drain optional G.711 and ME_DUMP_DIR training PCM diagnostic queues
 * through the background writers (not fsync). Control thread only: this can
 * wait for storage. No disk I/O or waiting occurs in the media enqueue path.
 * Clean engine shutdown finalizes .status.json sidecars; an overflow/error
 * leaves an explicitly incomplete prefix, never a tap with spliced gaps. */
void me_flush_diagnostic_captures(void);
/* Historical name retained as an alias; now also drains training PCM. */
void me_flush_g711_taps(void);
/* Mark this --lines worker's line busy/idle in ME_LINE_BUSY_DIR (if set). */
void me_line_busy_mark(int line, bool busy);
/* Offline runs only (v90_engine_replay --sync, v90_engine_peer): block until
 * the V.90 CP and Ja worker threads have nothing posted or running, so their
 * results land at the same media frame on every run.  Where the CP worker
 * could not start (WebAssembly) it serves the posted request itself.  Never
 * from a live media callback. */
void me_replay_wait_workers(void);
/* Offline replays only: cancel the echo of the RECORDED transmit tap
 * (live-tx.g711, one codeword per transmit octet from call start) instead of
 * the replay's own transmit, which stops matching the live call once Phase 4
 * timing differs (v90_engine_replay --echo-ref).  NULL turns it off. */
void me_replay_set_echo_reference(const uint8_t *tap, long len);
/* Flush the ME_IO_SCHEDULE record (see modem_engine.c). */
void me_flush_io_schedule(void);

/* Notify the engine that a SIP call has been connected (audio active). */
void me_on_sip_connected(void);
/* An outgoing call started on early media (ringback, before 200 OK): V.8's
 * negotiation timeout waits for the answer, bounded meanwhile by a carrier-
 * wait limit like S7 (ME_V8_RING_TIMEOUT_MS, default 60000).  Call after
 * me_on_sip_connected(). */
void me_on_sip_early_media(void);
/* The far end has answered (SIP 200 OK). */
void me_on_sip_answered(void);

/*
 * Clock recovery: fed by sip_modem.c's RTP transport tap (see clock_recovery.h).
 * me_cr_update() is called once per received RTP packet (transport thread);
 * me_cr_get_adjustment() is called once per RX audio frame (media thread),
 * before the frame is handed to me_rx_audio()/me_rx_g711(), to decide whether
 * to insert or drop one sample to stay locked to the remote sample clock.
 */
void me_cr_update(uint32_t rtp_ts, int64_t local_ns);
int  me_cr_get_adjustment(void);

/*
 * May the receive path splice a sample into the stream the modem consumes?
 *
 * Default: no, and the default is the whole point.  The premise this gate
 * used to carry -- "a slip is a timing correction on a modulated carrier,
 * the receiver's timing loop absorbs a repeated or missing sample and
 * nothing is lost" -- is measurably false, and it cost every long call.
 *
 * Measured on reference-data/artifacts/goal-matrix-115515Z/rate24000-r1, the one call in
 * the recorded rate matrix that ran 115.4 s at 100% clean -- and the only
 * one of the twelve whose log contains no cr_get_adjustment at all, the
 * other eleven injecting 8 to 81 of them and all eleven collapsing.
 * Replayed untouched it holds `sym err` 0.037 with 0% bad shell frames.
 * Duplicating a SINGLE codeword -- byte-exactly what the +1 branch in
 * sip_modem.c does -- collapses it to 0.68 for the rest of the call at
 * three of five instants tried (100% clean -> 2%, 7%, 49% at 35 s, 50 s,
 * 90 s) and is absorbed at the other two (100%, 99% at 70 s, 110 s).  So a
 * slip is not reliably fatal; it is fatal often enough that surviving the
 * eight a quiet call injects is a coin flip won eight times, which is why
 * the zero-slip call is the only one that ran clean.
 *
 * That it is sometimes absorbed is consistent rather than puzzling: one
 * sample is 0.4 T at 3200 baud, inside the half-symbol the receiver's slip
 * search covers -- but that search is gated on the eye still being open, so
 * it helps only when it fires first.  Injecting the OPPOSITE slip later
 * recovers a collapsed call (-> 54%), which is what proves the mechanism is
 * the NET SAMPLE OFFSET rather than the momentary disturbance: a spliced
 * sample is a step discontinuity plus, on a passband signal, a carrier
 * rotation (82 degrees per sample at 3200 baud low carrier), and no
 * decision-directed loop reacquires through it once the eye has shut.
 * Reproduce with tools/inject_sample_slips.py.
 *
 * It was never closing a loop that needed closing either.  cr_update()'s
 * error is RTP timestamp progression against OUR HOST's wall clock, not
 * jitter-buffer occupancy -- and editing the payload of a frame the buffer
 * has already handed over cannot change occupancy at all.  Meanwhile the
 * V.34-family receivers downstream carry a fractional interpolating timing
 * loop whose entire job is that same oscillator mismatch, continuously and
 * without splicing; v34_gardner_test asserts it tracks 50 ppm, against the
 * 7.2 ppm the peer actually drifts (tools/measure_timing_slips.py).  So the
 * correction duplicated the receiver's job in the one way the receiver
 * cannot absorb.  cr_update() is still fed, because drift is worth
 * measuring; only the splice is gone.
 *
 * ME_RX_CLOCK_SLIP=1 restores the old behaviour for A/B work.
 */
bool me_rx_g711_slip_permitted(void);

/*
 * Set the G.711 encoding law for V.90 downstream codeword generation.
 * Must be called before or at the same time as me_on_sip_connected().
 * V.90 uses different codeword tables for µ-law and A-law networks.
 */
void me_set_law(me_law_t law);
me_law_t me_get_law(void);

/* V.8 6.5/Table 7: network access is independent of the V.90 role.
 * SIP defaults to digital; physical telephone-line couplers set true after
 * me_init(), before starting a call. Reset by me_init(), not per call. */
void me_set_analogue_network_access(bool analogue);

/* Enable/disable ITU-T V.8bis negotiation before V.8 (reset by me_init()).
 * Overridden if the ME_V8BIS environment variable is explicitly set. */
void me_set_v8bis(bool enabled);

/* Whether a calling V.8 sends CI before the answer tone (reset by me_init()).
 * ME_V8_NO_CI=1 turns it off regardless. */
void me_set_v8_ci(bool enabled);

/* Whether we may change the rate of a V.34 call in data mode ourselves (default true).
 * A peer which ignores the V.34 11.6 request turns each one into a retrain. */
void me_set_v34_fall_forward(bool enabled);

/* Select V.90/V.92 analogue (true) vs digital (false) role (reset by me_init()).
 * Overridden if the ME_V90_ROLE environment variable is explicitly set. */
void me_set_v90_analogue_role(bool analogue);

/* Enable/disable verbose [ME]/[TRACE] debug output to stderr.
 * Also controllable via VPCM_ME_VERBOSE env var.
 * Pass --verbose on the sip_v90_modem command line to activate. */
void me_set_verbose(int v);  /* 0 = quiet, non-zero = verbose */

/* Notify the engine that a SIP call has been disconnected. */
void me_on_sip_disconnected(void);
/* The same, with the SIP final status of the call (486 busy, 503 network
 * unavailable, ...; 0 when no INVITE could be sent at all, -1 unknown), so a
 * call that never got as far as answering reports BUSY / NO DIALTONE / NO
 * CARRIER as V.250 6.2.7 and Table 8 have it. */
void me_on_sip_disconnected_status(int sip_status);

/* ------------------------------------------------------------------ */
/* Data I/O — called from data_interface (PTY thread)                 */
/* ------------------------------------------------------------------ */

/*
 * Push bytes from the application (upstream: PTY → modem → SIP).
 * Returns number of bytes accepted (may be less than len if buffer full).
 */
/* Bytes me_put_data() will accept right now. */
int me_put_space(void);
int me_put_data(const uint8_t *buf, int len);

/*
 * Move the DTE payload the PTY reader has exposed (di_read_data()) into the
 * engine, taking no more than me_put_space() allows, so a byte the engine
 * cannot take yet stays in the interface ring and holds the DTE back.
 * NOTHING ELSE feeds the transmit data path: every program that hosts the
 * engine on a PTY must call this periodically (sip_modem.c does it every
 * 10 ms tick), or the modem trains, connects and transmits idle marks for
 * the whole call.  Returns the number of bytes moved.
 */
int me_pump_dte(void);

/*
 * Pull bytes destined for the application (downstream: SIP → modem → PTY).
 * Returns number of bytes copied (0 if none available).
 */
int me_get_data(uint8_t *buf, int max_len);

/* ------------------------------------------------------------------ */
/* State query (for logging / diagnostics)                             */
/* ------------------------------------------------------------------ */

me_state_t      me_get_state(void);
me_modulation_t me_get_modulation(void);
void            me_get_diag_snapshot(me_diag_snapshot_t *snapshot);
const char     *me_state_to_str(me_state_t state);
const char     *me_modulation_to_str(me_modulation_t modulation);
const char     *me_law_to_str(me_law_t law);

/*
 * Returns the SIP URI requested by the last ATD command (ME_DIALING state).
 * The returned pointer is valid until the next call to me_dial().
 */
const char *me_get_dial_uri(void);

/* V.250 6.8.4 +PMHR: ask for V.92 modem-on-hold at the next opportunity.
 * Safe from the AT path (takes no engine lock).  -1 when modem-on-hold is not
 * armed on a call in data mode; the answer arrives as di_report_pmhr(). */
int me_v92_mh_request(void);

#endif /* MODEM_ENGINE_H */
