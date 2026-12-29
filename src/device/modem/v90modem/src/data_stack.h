/*
 * data_stack.h — DTE-side data framing between the serial byte stream and
 * the modem datapump bit stream.
 *
 * The datapump (V.22bis/V.34/V.90) moves a synchronous bit stream. The DTE
 * moves async serial bytes. This module owns what the bits in between mean:
 *
 *   DS_FRAMING_V14  — V.14 async character framing (start + 8 data LSB-first
 *                     + stop, mark idle). This is what a real analog modem
 *                     produces in buffered async mode without error
 *                     correction, so it is the default.
 *   DS_FRAMING_RAW  — legacy raw byte shuttle (8 data bits, no framing).
 *                     Only interoperates with another instance of this
 *                     software; kept for loopback debugging.
 *
 *   DS_FRAMING_V42  — V.42 detection/XID/LAPM framing through SpanDSP.
 *   DS_FRAMING_MNP  — MNP 2-4 (mnp.c), the V.42 (1988-1996) Annex A
 *                     alternative procedure: entered when V.42 detection finds
 *                     no LAPM peer and the alternative is allowed, or directly.
 *                     Optional MNP5 compression (mnp5.c) is proprietary, not
 *                     part of Annex A.
 *
 * Threading: all calls are expected from the engine/RTP clock domain. The
 * DTE-side pull/push callbacks are the boundary to other threads and must
 * be thread-safe themselves (the engine wires them to mutex-guarded rings).
 */

#ifndef DATA_STACK_H
#define DATA_STACK_H

#include <stdbool.h>
#include <stdint.h>

typedef struct v42_state_s v42_state_t;
typedef struct v42bis_state_s v42bis_state_t;
typedef struct v44_encoder_s v44_encoder_t;
typedef struct v44_decoder_s v44_decoder_t;
typedef struct v42_v44_parameters_s v42_v44_parameters_t;
typedef struct mnp_s mnp_t;
typedef struct mnp5_s mnp5_t;

typedef enum {
    DS_FRAMING_RAW = 0,
    DS_FRAMING_V14 = 1,
    DS_FRAMING_V42 = 2,
    DS_FRAMING_MNP = 3
} ds_framing_t;

typedef enum {
    DS_LINK_DETECTING,
    DS_LINK_DETECTED,
    DS_LINK_XID_NEGOTIATED,
    DS_LINK_CONNECTED,
    DS_LINK_UNSUPPORTED,
    DS_LINK_DISCONNECTED,
    DS_LINK_ERROR,
    /* V.42 detection found no error-control peer and the stack was told that is
     * acceptable (V.250 +ES fallback "optional"): it has dropped to V.14
     * buffered mode on the same line rate.  Reported from the next line-side
     * call, never from inside V.42's own callback. */
    DS_LINK_FALLBACK,
    /* V.42 detection found no LAPM peer and the alternative procedure is
     * allowed: the stack has switched to MNP and is establishing it (the
     * originator sends LR; the answerer has just received one).  CONNECTED,
     * UNSUPPORTED or FALLBACK follows. */
    DS_LINK_ALTERNATIVE
} ds_link_event_t;

/* Pull one DTE byte to transmit; return -1 when none is pending. */
typedef int (*ds_pull_byte_fn)(void *ctx);
/* Push one received DTE byte. */
typedef void (*ds_push_byte_fn)(void *ctx, uint8_t byte);
typedef void (*ds_link_event_fn)(void *ctx, ds_link_event_t event);
/* Free octets in the queue that ds_push_byte_fn feeds. */
typedef int (*ds_rx_room_fn)(void *ctx);

/* ds_tx_get_bit() returns this when framing is RAW and no data is pending.
 * V.14 and V.42 always return a clocked line bit. */
#define DS_TX_NO_DATA (-1)

typedef struct {
    ds_framing_t framing;
    ds_pull_byte_fn pull;
    void *pull_ctx;
    ds_push_byte_fn push;
    void *push_ctx;

    /* V.42 mode (opaque SpanDSP state). */
    v42_state_t *v42;
    v42bis_state_t *v42bis;
    mnp5_t *mnp5_encoder, *mnp5_decoder;
    bool mnp5_offer;
    v44_encoder_t *v44_encoder;
    v44_decoder_t *v44_decoder;
    bool calling_party;
    bool compression_failed;
    uint8_t compressed_tx[1024];
    int compressed_tx_len;
    int compressed_tx_pos;
    bool compressed_tx_unflushed;  /* encoder holds input not yet flushed */
    uint64_t v42_tx_wire_bytes;
    uint64_t v42_rx_wire_bytes;
    ds_link_event_fn link_event;
    void *link_event_ctx;
    bool link_ready;
    bool suspended;                /* V.92 9.10.3 modem-on-hold */
    bool fallback_buffered;        /* unsupported peer => V.14 instead of failing */
    bool demote_pending;
    /* Answerer's T400 counted on received bits (V.42 7.2.1.3); 0 = off. */
    int rx_t400_bits;
    int t400_ms;                   /* the T400 it counts, for re-arming */
    int t400_rx_rate;              /* the rate those bits arrive at; 0 = line_bit_rate */
    /* MNP (DS_FRAMING_MNP, or the answerer's LR watch during V.42 detection). */
    mnp_t *mnp;
    bool alternative_ok;           /* MNP after V.42 detection finds no LAPM */
    bool mnp_confirm_peer;         /* require a data-phase response from the MNP peer */
    bool demote_to_mnp;            /* demote_pending's target: MNP, not V.14 */
    int mnp_framing_mode;          /* offered in LR; 0 = 3 */
    /* V.42 Appendix I.3 b): characters a non-error-correcting peer sent
     * during the failed detection phase, forwarded on fallback. Size this
     * for the longer V.90 answerer wait, up to the engine's DTE RX queue. */
    uint8_t detect_rx[65535];
    int detect_rx_len;
    uint64_t detect_rx_dropped;

    /* TX shift register: bit 0 is the next bit on the line.  V.14 keeps
     * start+data here and emits the rate-adapted stop/idle marks separately. */
    uint16_t tx_shift;
    int tx_bits;
    int tx_mark_bits;

    /* V.14 rate adaptation.  Rates are bit/s.  The accumulator schedules
     * the number of synchronous line bits occupied by each 8N1 character. */
    int dte_bit_rate;
    int line_bit_rate;
    uint64_t tx_rate_accum;

    /* RX character assembly */
    int rx_hunting;      /* 1 = waiting for a start bit */
    uint8_t rx_shift;
    int rx_bits;

    /* V.42 8.4.7 receive flow control (ds_set_rx_room). */
    ds_rx_room_fn rx_room;
    void *rx_room_ctx;
    int rx_busy_below;             /* enter busy with less room than this */
    int rx_clear_above;            /* leave it with at least this much */
    bool rx_busy;
    unsigned rx_room_poll;
    uint64_t rx_busy_spells;

    /* Statistics */
    uint64_t tx_chars;
    uint64_t rx_chars;
    uint64_t tx_deleted_stop_bits;
    uint64_t tx_extra_mark_bits;
    uint64_t rx_deleted_stop_bits;
    uint64_t rx_invalid_bits;
} data_stack_t;

void ds_init(data_stack_t *s,
             ds_framing_t framing,
             ds_pull_byte_fn pull, void *pull_ctx,
             ds_push_byte_fn push, void *push_ctx);

/* Initialize a V.42 LAPM stack and start detection/establishment. */
int ds_init_v42(data_stack_t *s,
                bool calling_party,
                bool detect,
                int line_bit_rate,
                ds_pull_byte_fn pull, void *pull_ctx,
                ds_push_byte_fn push, void *push_ctx,
                ds_link_event_fn link_event, void *link_event_ctx);

/* Explicit Annex A compression offer; P0=0 selects plain LAPM. The default
 * ds_init_v42 offers both directions, 1024 codewords, 32-byte strings. */
int ds_init_v42_ex(data_stack_t *s, bool calling_party, bool detect,
                   int line_bit_rate, int p0, int p1, int p2,
                   ds_pull_byte_fn pull, void *pull_ctx,
                   ds_push_byte_fn push, void *push_ctx,
                   ds_link_event_fn link_event, void *link_event_ctx);

/* V.44 modem stream mode, with local directional Annex A proposals. Passing
 * NULL uses 512 codewords, 32-byte strings and 1024-byte history each way. */
int ds_init_v44(data_stack_t *s, bool calling_party, bool detect, int line_bit_rate,
                const v42_v44_parameters_t *parameters,
                ds_pull_byte_fn pull, void *pull_ctx,
                ds_push_byte_fn push, void *push_ctx,
                ds_link_event_fn link_event, void *link_event_ctx);

/* MNP only, no V.42 detection (V.250 +ES orig_rqst 4, ans_fbk 6).  The
 * originator sends LR at once; the answerer waits answer_wait_ms (0 = 10 s)
 * for one.  ds_set_fallback_buffered() decides what a failure does. */
int ds_init_mnp(data_stack_t *s, bool calling_party, int line_bit_rate, int answer_wait_ms,
                ds_pull_byte_fn pull, void *pull_ctx,
                ds_push_byte_fn push, void *push_ctx,
                ds_link_event_fn link_event, void *link_event_ctx);

/* V.42 7.2.1.2/7.2.1.3 with the (pre-2002) Annex A alternative procedure:
 * when detection finds no LAPM peer, try MNP before ds_set_fallback_buffered()
 * applies.  The answerer also watches the detection-phase bits for an MNP LR
 * and switches as soon as one arrives.  Call after ds_init_v42*(). */
void ds_set_alternative(data_stack_t *s, bool enable);

/* The framing mode this end offers in its LR (Annex A A.6.4.1.5): 3 (the
 * default) asks for the bit-oriented data phase, 2 for octet-oriented.  Call
 * before the line starts. */
void ds_set_mnp_framing_mode(data_stack_t *s, int mode);
/* Proprietary MNP5 compression, both directions or neither. Call immediately
 * after init, before clocking any bits or allowing the alternative procedure. */
int ds_set_mnp5(data_stack_t *s, bool enable);

/* Release protocol resources. Safe after any successful ds_init call. */
void ds_release(data_stack_t *s);
/* V.42 7.2.1.3: set T400 (ms) and restart it if detection is still running. */
void ds_v42_restart_t400(data_stack_t *s, int t400_ms);
/* The receive rate the answerer's T400 is counted at, where it differs from the
 * transmit rate the stack runs at. For the next (re)start of T400. */
void ds_v42_set_t400_rx_rate(data_stack_t *s, int bit_rate);
/* ME_V42_T400_MS, or 0 for V.42's 750 ms default. */
int ds_v42_t400_ms(void);

/* V.250 +ES: when detection reports a peer without V.42, fall back to buffered
 * mode (V.14 framing, no error control) rather than reporting the call failed.
 * Call after ds_init_v42*() -- ds_init() clears it. */
void ds_set_fallback_buffered(data_stack_t *s, bool enable);

/* What compression the negotiated link is using, from this side's point of
 * view: scheme 0 none, 1 V.42bis, 2 V.44, 3 MNP5. False/false when none. */
void ds_compression_state(const data_stack_t *s, int *scheme, bool *tx, bool *rx);

bool ds_link_is_ready(const data_stack_t *s);
void ds_stop_link(data_stack_t *s);

/* V.92 9.10.3 (Amd.2): suspend error correction for modem-on-hold and
 * resume it afterwards at the new line rate (0 keeps the old one).  Resume
 * is NOT a new connection: no detection, no XID, no SABME, V.42bis/V.44
 * dictionaries kept, and the C/R roles stay those of the original call
 * even though Phase 1 after the hold may put this modem in the other role
 * (Cor.1 9.10.2.1).  So never ds_release()/ds_init_*() across a hold. */
void ds_suspend_link(data_stack_t *s);
void ds_resume_link(data_stack_t *s, int line_bit_rate);
bool ds_link_is_suspended(const data_stack_t *s);

/* V.42 receive flow control.  A DTE that drains slower than the link
 * delivers must not lose octets that LAPM has already acknowledged, so with
 * error control the stack enters the own-receiver busy condition (RNR, V.42
 * 8.4.7) once room() reports fewer than busy_below free octets, and clears it
 * (RR/REJ) at clear_above.  busy_below must cover one I frame's worth of
 * decompressed output, since a frame already accepted cannot be refused.
 * Without error control there is nothing to tell the peer, and the queue's
 * own overrun handling applies.  Call after ds_init_v42*()/ds_init_v44(). */
void ds_set_rx_room(data_stack_t *s, ds_rx_room_fn room, void *ctx,
                    int busy_below, int clear_above);

/* A retrain changed the line rate under a link that stays up (V.34 11.5,
 * V.90 9.5): V.42's timers run on the transmit bit clock, so T401/T403 must
 * be re-expressed in bits at the new rate.  Nothing else changes. */
void ds_set_line_bit_rate(data_stack_t *s, int line_bit_rate);
/* The physical layer has just retrained or renegotiated (V.34 11.5/11.6,
 * V.90 9.5/9.6) under a live link: take the new rate, and let an MNP
 * establishment still in progress restart its LR exchange (mnp_line_restored). */
void ds_line_restored(data_stack_t *s, int line_bit_rate);

/* Reset framing state (e.g. on retrain) without dropping callbacks. */
void ds_reset(data_stack_t *s);

/* Configure V.14 rate adaptation.  dte_bit_rate is the virtual asynchronous
 * DTE rate and line_bit_rate is the synchronous datapump bit rate.  Equal
 * rates produce ordinary 8N1 (10 line bits per character).  A modest DTE
 * overspeed deletes stop bits as permitted by V.14; an underspeed inserts
 * additional mark bits.  Non-positive values restore equal-rate 8N1. */
void ds_set_v14_rates(data_stack_t *s, int dte_bit_rate, int line_bit_rate);

/* Line side, bit-oriented (V.22bis / V.34 datapump callbacks).
 * Returns 0/1, or DS_TX_NO_DATA in RAW framing when idle. */
/* Optional process-local passive line observer. Install before media starts. */
void ds_set_wire_observer(void (*observer)(data_stack_t *, int, int));
int ds_tx_get_bit(data_stack_t *s);
void ds_rx_put_bit(data_stack_t *s, int bit);
/* V.14 framing with no character part-sent: marks from here on are idle
 * (V.14 4.1), not a break inside a character. */
bool ds_tx_between_characters(const data_stack_t *s);

/* Line side, packed-byte oriented (V.90 codeword mapper input/output).
 * Bits are packed LSB-first, matching the datapump byte order. The TX fill
 * always produces len bytes: framed characters while DTE data is pending,
 * idle fill (mark for V.14, zeros for RAW) otherwise. */
void ds_tx_fill_bytes(data_stack_t *s, uint8_t *out, int len);
void ds_rx_push_bytes(data_stack_t *s, const uint8_t *in, int len);

#endif
