/*
 * data_stack.c — V.14/raw, LAPM/MNP and compression between DTE bytes and
 * the datapump bit stream. See data_stack.h for the layer contract.
 */

#include <stdio.h>
#include "data_stack.h"
#include "mnp.h"
#include "mnp5.h"
#include "v44.h"

#include <spandsp.h>

#include <string.h>
#include <stdlib.h>

/* Optional byte-level diagnostic at the DTE/compressor/LAPM boundary.
   Capture only with test credentials: this includes outgoing plaintext. */
static void ds_dump_tx_bytes(const char *stage, const uint8_t *msg, int len)
{
    static FILE *dump;
    static bool tried;
    if (!tried)
    {
        const char *path = getenv("DS_TX_FRAME_DUMP");
        tried = true;
        if (path && *path) dump = fopen(path, "w");
    }
    if (!dump || len <= 0) return;
    fprintf(dump, "%s ", stage);
    for (int i = 0; i < len; i++) fprintf(dump, "%02x", msg[i]);
    fputc('\n', dump);
    fflush(dump);
}

static void ds_compression_release(data_stack_t *s)
{
    if (s->v42bis)
        v42bis_free(s->v42bis);
    s->v42bis = NULL;
    mnp5_free(s->mnp5_encoder);
    mnp5_free(s->mnp5_decoder);
    s->mnp5_encoder = s->mnp5_decoder = NULL;
    v44_encoder_free(s->v44_encoder);
    v44_decoder_free(s->v44_decoder);
    s->v44_encoder = NULL;
    s->v44_decoder = NULL;
    s->compressed_tx_len = s->compressed_tx_pos = 0;
    s->compressed_tx_unflushed = false;
}

static void ds_compression_error(data_stack_t *s)
{
    if (s->compression_failed)
        return;
    s->compression_failed = true;
    s->link_ready = false;
    if (s->link_event)
        s->link_event(s->link_event_ctx, DS_LINK_ERROR);
    if (s->v42)
        v42_stop(s->v42);
    if (s->mnp)
        mnp_stop(s->mnp);
}

static void ds_compressed_output(void *user_data, const uint8_t *msg, int len)
{
    data_stack_t *s = user_data;
    if (len > (int)sizeof(s->compressed_tx) - s->compressed_tx_len)
    {
        ds_compression_error(s);
        return;
    }
    memcpy(s->compressed_tx + s->compressed_tx_len, msg, (size_t)len);
    s->compressed_tx_len += len;
}

static void ds_decoded_output(void *user_data, const uint8_t *msg, int len)
{
    data_stack_t *s = user_data;
    if (s->compression_failed)
        return;
    for (int i = 0; i < len; i++)
    {
        if (s->push)
            s->push(s->push_ctx, msg[i]);
        s->rx_chars++;
    }
}

static int ds_v42_get_frame(void *user_data, uint8_t *msg, int max_len)
{
    data_stack_t *s = user_data;
    uint8_t input[128];
    int len = 0;
    if (s->compression_failed || max_len <= 0)
        return 0;
    if (s->v42bis || s->v44_encoder || s->mnp5_encoder)
    {
        /* Compress each byte once. LAPM retains the resulting I-frame for
           retransmission; it must never re-enter the dictionary on retry.

           Fill the frame.  LAPM's window is k FRAMES (V.42 8.4), so on a
           link whose round trip exceeds k frame times every frame that goes
           out short is window wasted.  This used to compress at most 128 DTE
           octets per frame and flush, so a 128-octet I-frame carried the
           compressed form of 128 octets -- ~29 octets of digits -- and
           V.42bis bought nothing at all once the window closed: 15 frames x
           128 DTE octets per round trip whatever the compression ratio, the
           same ~20 kbit/s both ways on a 54666/31200 call.  Now input is
           compressed until a whole frame of output is pending, and the
           encoder is flushed (V.42bis 7.9, an octet-aligned FLUSH) only when
           the DTE has nothing more to give, so nothing is held back while
           the link waits for data. */
        if (s->compressed_tx_pos > 0)
        {
            int pending = s->compressed_tx_len - s->compressed_tx_pos;

            memmove(s->compressed_tx, s->compressed_tx + s->compressed_tx_pos, (size_t)pending);
            s->compressed_tx_len = pending;
            s->compressed_tx_pos = 0;
        }
        /* Headroom for one chunk's worst-case expansion plus an encoder
           output burst (v42bis_init() below emits in 256-octet blocks). */
        while (s->compressed_tx_len < max_len
               && (int)sizeof(s->compressed_tx) - s->compressed_tx_len >= 512
               && !s->compression_failed)
        {
            int rc;

            len = 0;
            while (len < (int)sizeof(input) && s->pull)
            {
                int byte = s->pull(s->pull_ctx);
                if (byte < 0)
                    break;
                input[len++] = (uint8_t)byte;
            }
            if (len == 0)
            {
                if (s->compressed_tx_unflushed)
                {
                    rc = s->mnp5_encoder ? mnp5_flush(s->mnp5_encoder)
                         : s->v44_encoder ? v44_encoder_flush(s->v44_encoder)
                                          : v42bis_compress_flush(s->v42bis);
                    s->compressed_tx_unflushed = false;
                    if (rc != 0)
                        ds_compression_error(s);
                }
                break;
            }
            ds_dump_tx_bytes("DTE", input, len);
            s->tx_chars += len;
            rc = s->mnp5_encoder ? mnp5_encode(s->mnp5_encoder, input, (size_t)len)
               : s->v44_encoder ? v44_encoder_feed(s->v44_encoder, input, (size_t)len)
                                : v42bis_compress(s->v42bis, input, len);
            s->compressed_tx_unflushed = true;
            if (rc != 0)
                ds_compression_error(s);
        }
        if (s->compression_failed)
            return 0;
        len = s->compressed_tx_len - s->compressed_tx_pos;
        if (len > max_len)
            len = max_len;
        memcpy(msg, s->compressed_tx + s->compressed_tx_pos, (size_t)len);
        s->compressed_tx_pos += len;
    }
    else
    {
        while (len < max_len && s->pull)
        {
            int byte = s->pull(s->pull_ctx);
            if (byte < 0)
                break;
            msg[len++] = (uint8_t)byte;
        }
        s->tx_chars += len;
        ds_dump_tx_bytes("DTE", msg, len);
    }
    ds_dump_tx_bytes("LAPM", msg, len);
    s->v42_tx_wire_bytes += len;
    return len;
}

/* V.42 8.4.7 own-receiver busy, with hysteresis, from the DTE queue's room.
   Only while the link is up: before that there is no connected state to be
   busy in, and reset_lapm() clears the condition on every establishment. */
static void ds_rx_flow_check(data_stack_t *s)
{
    int room;
    bool busy;

    if (!s->rx_room  ||  (!s->v42  &&  !s->mnp))
        return;
    if (!s->link_ready  ||  s->suspended)
    {
        s->rx_busy = false;
        return;
    }
    room = s->rx_room(s->rx_room_ctx);
    busy = s->rx_busy  ?  (room < s->rx_clear_above)  :  (room < s->rx_busy_below);
    if (busy != s->rx_busy  &&  busy)
        s->rx_busy_spells++;
    s->rx_busy = busy;
    if (s->v42)
        v42_set_local_busy_status(s->v42, busy);
    else
        mnp_set_local_busy(s->mnp, busy);
}

void ds_set_rx_room(data_stack_t *s, ds_rx_room_fn room, void *ctx,
                    int busy_below, int clear_above)
{
    s->rx_room = room;
    s->rx_room_ctx = ctx;
    s->rx_busy_below = busy_below;
    s->rx_clear_above = (clear_above > busy_below)  ?  clear_above  :  busy_below;
    s->rx_busy = false;
}

static void ds_v42_put_frame(void *user_data, const uint8_t *msg, int len)
{
    data_stack_t *s = user_data;
    if (!msg || len <= 0 || s->compression_failed)
        return;
    s->v42_rx_wire_bytes += len;
    if (s->mnp5_decoder)
    {
        if (mnp5_decode(s->mnp5_decoder, msg, (size_t)len) != 0)
            ds_compression_error(s);
    }
    else if (s->v44_decoder)
    {
        if (v44_decoder_feed(s->v44_decoder, msg, (size_t)len) != 0)
            ds_compression_error(s);
    }
    else if (s->v42bis)
    {
        if (v42bis_decompress(s->v42bis, msg, len) != 0)
            ds_compression_error(s);
        else
            v42bis_decompress_flush(s->v42bis);
    }
    else
        ds_decoded_output(s, msg, len);
    /* Before the next frame can be accepted. */
    ds_rx_flow_check(s);
}

static void ds_v42_status(void *user_data, int status)
{
    data_stack_t *s = (data_stack_t *)user_data;
    ds_link_event_t event;
    bool report = true;

    switch (status) {
    case V42_STATUS_DETECTING:
        event = DS_LINK_DETECTING;
        break;
    case V42_STATUS_DETECTION_SUCCEEDED:
        event = DS_LINK_DETECTED;
        break;
    case V42_STATUS_XID_NEGOTIATED:
    {
        v42_negotiated_parameters_t p;
        ds_compression_release(s);
        s->compression_failed = false;
        if (v42_get_negotiated_parameters(s->v42, &p) != 0)
        {
            ds_compression_error(s);
            return;
        }
        if (p.v44_valid && p.v44.directions)
        {
            if (p.v44.directions & 1)
                s->v44_encoder = v44_encoder_init(p.v44.tx_codewords, p.v44.tx_max_string,
                                                  p.v44.tx_history, ds_compressed_output, s);
            if (p.v44.directions & 2)
                s->v44_decoder = v44_decoder_init(p.v44.rx_codewords, p.v44.rx_max_string,
                                                  p.v44.rx_history, ds_decoded_output, s);
            if (((p.v44.directions & 1) && !s->v44_encoder)
                || ((p.v44.directions & 2) && !s->v44_decoder))
            {
                ds_compression_error(s);
                return;
            }
        }
        else if (p.compression_p0)
        {
            /* Annex A P0 bit 0 means initiator->responder. SpanDSP's codec
               API uses bit 1 for local encoding and bit 0 for decoding. */
            int local_p0 = s->calling_party
                           ? ((p.compression_p0 & 1) << 1) | ((p.compression_p0 & 2) >> 1)
                           : p.compression_p0;
            s->v42bis = v42bis_init(NULL, local_p0, p.compression_p1, p.compression_p2,
                                   ds_compressed_output, s, 256,
                                   ds_decoded_output, s, 256);
            if (!s->v42bis)
            {
                ds_compression_error(s);
                return;
            }
        }
        /* Diagnostic A/B for V.42bis 7.8.1/7.9: compressed transfer
           makes the line-ending delivery independent of transparent buffering. */
        if (s->v42bis && getenv("DS_V42BIS_FORCE_COMPRESSED"))
            v42bis_compression_control(s->v42bis, V42BIS_COMPRESSION_MODE_ALWAYS);
        event = DS_LINK_XID_NEGOTIATED;
        break;
    }
    case V42_STATUS_DETECTION_UNSUPPORTED:
        s->link_ready = false;
        /* V.42 7.2.1.2: "the originator may fall back to non-error-correcting
         * mode or may attempt to detect the presence of an alternative
         * error-correcting capability" -- MNP's LR, before any fallback.  The
         * answerer has been watching for an LR all through T400 (ds_rx_put_bit)
         * and saw none, so its verdict stands. */
        if (s->alternative_ok  &&  s->calling_party) {
            s->demote_pending = true;
            s->demote_to_mnp = true;
            return;
        }
        if (s->fallback_buffered) {
            /* V.42 is still running underneath this callback, so it cannot be
             * torn down here; the next line-side call does it. */
            s->demote_pending = true;
            return;
        }
        event = DS_LINK_UNSUPPORTED;
        break;
    case SIG_STATUS_LINK_CONNECTED:
        if (s->compression_failed && !s->v42bis)
            return;
        s->compression_failed = false;
        /* V.42 Appendix I.3: a successful detection delivers none of its bits. */
        s->detect_rx_len = 0;
        /* V.42bis 5.6: every L-ESTABLISH indication/confirmation is
           C-INIT, including SABME re-establishment without a fresh XID. */
        s->compressed_tx_len = s->compressed_tx_pos = 0;
    s->compressed_tx_unflushed = false;
        if (s->v42bis && v42bis_restart(s->v42bis) != 0)
        {
            ds_compression_error(s);
            return;
        }
        if (s->v44_encoder) v44_encoder_reset(s->v44_encoder);
        if (s->v44_decoder) v44_decoder_reset(s->v44_decoder);
        s->link_ready = true;
        event = DS_LINK_CONNECTED;
        break;
    case SIG_STATUS_LINK_DISCONNECTED:
        ds_compression_release(s);
        s->link_ready = false;
        event = DS_LINK_DISCONNECTED;
        break;
    case SIG_STATUS_LINK_ERROR:
        s->link_ready = false;
        event = DS_LINK_ERROR;
        break;
    default:
        report = false;
        break;
    }
    if (report && s->link_event)
        s->link_event(s->link_event_ctx, event);
}

void ds_init(data_stack_t *s,
             ds_framing_t framing,
             ds_pull_byte_fn pull, void *pull_ctx,
             ds_push_byte_fn push, void *push_ctx)
{
    memset(s, 0, sizeof(*s));
    s->framing = framing;
    s->pull = pull;
    s->pull_ctx = pull_ctx;
    s->push = push;
    s->push_ctx = push_ctx;
    s->rx_hunting = 1;
    s->dte_bit_rate = 1;
    s->line_bit_rate = 1;
}

/* V.42 9.2.2: "While no default value is specified for N400, it shall have
   a minimum value of 1."  SpanDSP's own 5 with T401 = 1 s gives up on link
   establishment after ~6 s, and the RasFinder (MT5634) has been measured
   answering our first XID 4.7 s into a data mode that follows a retrain
   (rf-tower-fb-19) and not inside 6 s at all on two other calls (fb-17,
   fb-18), each of which then tore down a clean 16800 data mode.  20 gives
   ~20 s. */
/* ME_V42_T400_MS overrides V.42 9.1.1's 750 ms T400; 0 = default. */
int ds_v42_t400_ms(void)
{
    const char *v = getenv("ME_V42_T400_MS");

    return (v  &&  atoi(v) > 0  &&  atoi(v) <= 60000)  ?  atoi(v)  :  0;
}

static int ds_v42_n400(void)
{
    return 20;
}

#define DS_T400_DEFAULT_MS 750           /* V.42 9.1.1 */
#define DS_T400_TX_BACKSTOP_MS 10000

/* V.42 7.2.1.3: the answerer examines "the incoming bit stream" for the ODP,
   and falls back if it is not observed within T400 of the physical
   connection.  SpanDSP clocks T400 on transmitted bits, and here transmit
   runs ahead of receive by our own buffering (jitter buffer, media frames,
   demodulator): 1214 bits, 506 ms, on a live V.22bis call from a CX93001 --
   two thirds of a 750 ms meant for propagation.  On the first such call the
   CX's ODP came a quarter of a second later than on the next, and we fell
   back to V.14 with its ODP and the MNP LRs after it ignored.  The answerer therefore counts T400 on received
   bits (ds_rx_put_bit), and the transmit-clocked timer is only a backstop for
   a receiver that delivers nothing.  0 = the default.  The bits are counted
   at line_bit_rate, so where receive is slower than that (V.90's upstream)
   T400 is longer in proportion -- the safe direction.  x2 can start with
   receive the faster (29333 down, 31200 up), and gives its rate
   (ds_v42_set_t400_rx_rate).  The originator's T400
   (waiting for ADP) is unchanged. */
static void ds_arm_t400(data_stack_t *s, int t400_ms)
{
    int ms = (t400_ms > 0)  ?  t400_ms  :  DS_T400_DEFAULT_MS;

    if (s->calling_party) {
        s->rx_t400_bits = 0;
        v42_set_t400(s->v42, t400_ms);
        return;
    }
    s->t400_ms = ms;
    s->rx_t400_bits = (int) ((int64_t) ms*(s->t400_rx_rate > 0  ?  s->t400_rx_rate  :  s->line_bit_rate)/1000);
    if (s->rx_t400_bits < 1)
        s->rx_t400_bits = 1;
    v42_set_t400(s->v42, ms + DS_T400_TX_BACKSTOP_MS);
}

int ds_init_v42_ex(data_stack_t *s,
                bool calling_party,
                bool detect,
                int line_bit_rate, int p0, int p1, int p2,
                ds_pull_byte_fn pull, void *pull_ctx,
                ds_push_byte_fn push, void *push_ctx,
                ds_link_event_fn link_event, void *link_event_ctx)
{
    if (p1 > V42BIS_MAX_CODEWORDS)
        return -1;
    ds_init(s, DS_FRAMING_V42, pull, pull_ctx, push, push_ctx);
    s->calling_party = calling_party;
    s->link_event = link_event;
    s->link_event_ctx = link_event_ctx;
    s->v42 = v42_init(NULL,
                      calling_party,
                      detect,
                      ds_v42_get_frame,
                      ds_v42_put_frame,
                      s);
    if (!s->v42)
        return -1;
    v42_set_status_callback(s->v42, ds_v42_status, s);
    v42_set_n400(s->v42, ds_v42_n400());
    if (v42_set_compression(s->v42, p0, p1, p2) != 0
        || v42_set_bit_rate(s->v42, line_bit_rate) != 0) {
        v42_free(s->v42);
        s->v42 = NULL;
        return -1;
    }
    s->line_bit_rate = line_bit_rate;
    ds_arm_t400(s, ds_v42_t400_ms());
    v42_restart(s->v42);
    return 0;
}

int ds_init_v42(data_stack_t *s, bool calling_party, bool detect,
                int line_bit_rate, ds_pull_byte_fn pull, void *pull_ctx,
                ds_push_byte_fn push, void *push_ctx,
                ds_link_event_fn link_event, void *link_event_ctx)
{
    return ds_init_v42_ex(s, calling_party, detect, line_bit_rate, 3, 1024, 32,
                          pull, pull_ctx, push, push_ctx, link_event, link_event_ctx);
}

int ds_init_v44(data_stack_t *s, bool calling_party, bool detect, int line_bit_rate,
                const v42_v44_parameters_t *parameters,
                ds_pull_byte_fn pull, void *pull_ctx,
                ds_push_byte_fn push, void *push_ctx,
                ds_link_event_fn link_event, void *link_event_ctx)
{
    static const v42_v44_parameters_t defaults = {0, 3, 512, 512, 32, 32, 1024, 1024};
    /* Configure before restarting: no stale V.42bis XID may be queued. */
    ds_init(s, DS_FRAMING_V42, pull, pull_ctx, push, push_ctx);
    s->calling_party = calling_party;
    s->link_event = link_event;
    s->link_event_ctx = link_event_ctx;
    s->v42 = v42_init(NULL, calling_party, detect, ds_v42_get_frame, ds_v42_put_frame, s);
    if (!s->v42)
        return -1;
    v42_set_status_callback(s->v42, ds_v42_status, s);
    v42_set_n400(s->v42, ds_v42_n400());
    if (v42_set_v44(s->v42, parameters ? parameters : &defaults) != 0
        || v42_set_bit_rate(s->v42, line_bit_rate) != 0)
    {
        ds_release(s);
        return -1;
    }
    s->line_bit_rate = line_bit_rate;
    ds_arm_t400(s, ds_v42_t400_ms());
    v42_restart(s->v42);
    return 0;
}

void ds_v42_set_t400_rx_rate(data_stack_t *s, int bit_rate)
{
    if (s)
        s->t400_rx_rate = bit_rate;
}

void ds_v42_restart_t400(data_stack_t *s, int t400_ms)
{
    if (s  &&  s->v42) {
        ds_arm_t400(s, t400_ms);
        v42_restart_t400(s->v42);
    }
}

void ds_release(data_stack_t *s)
{
    if (s)
        ds_compression_release(s);
    if (s && s->v42) {
        v42_free(s->v42);
        s->v42 = NULL;
    }
    if (s && s->mnp) {
        mnp_free(s->mnp);
        s->mnp = NULL;
    }
    if (s)
        s->link_ready = false;
}

void ds_set_fallback_buffered(data_stack_t *s, bool enable)
{
    s->fallback_buffered = enable;
}

void ds_compression_state(const data_stack_t *s, int *scheme, bool *tx, bool *rx)
{
    *scheme = 0;
    *tx = *rx = false;
    if (s->mnp5_encoder || s->mnp5_decoder) {
        *scheme = 3;
        *tx = s->mnp5_encoder != NULL;
        *rx = s->mnp5_decoder != NULL;
    } else if (s->v44_encoder || s->v44_decoder) {
        *scheme = 2;
        *tx = s->v44_encoder != NULL;
        *rx = s->v44_decoder != NULL;
    } else if (s->v42bis && s->v42) {
        v42_negotiated_parameters_t p;

        if (v42_get_negotiated_parameters(s->v42, &p) == 0 && p.compression_p0) {
            /* Annex A P0 bit 0 is initiator -> responder. */
            bool fwd = (p.compression_p0 & 1) != 0;
            bool rev = (p.compression_p0 & 2) != 0;

            *scheme = 1;
            *tx = s->calling_party ? fwd : rev;
            *rx = s->calling_party ? rev : fwd;
        }
    }
}

/* Framing mode offered in LR (Annex A A.6.4.1.5): 3, the bit-oriented one. */
#define DS_MNP_SERVICE_CLASS 3
/* Originator LRs before giving up: after a failed V.42 detection the far end
 * is most likely not error-correcting at all, and every LR is noise to its
 * DTE (V.42 Appendix I), so try briefly; asked for MNP directly, try longer. */
#define DS_MNP_LR_TRIES_AFTER_V42 3
#define DS_MNP_LR_TRIES_DIRECT 10
#define DS_MNP_ANSWER_WAIT_MS 10000

static void ds_mnp_status(void *user_data, int status)
{
    data_stack_t *s = user_data;
    ds_link_event_t event;

    switch (status) {
    case MNP_STATUS_LR_SEEN:
        /* V.42 7.2.1.3: an alternative procedure protocol frame ends the
         * answerer's detection phase.  V.42 is running underneath this call
         * (ds_rx_put_bit feeds both), so switch on the next line-side call. */
        if (s->framing == DS_FRAMING_V42) {
            s->demote_pending = true;
            s->demote_to_mnp = true;
        }
        return;
    case MNP_STATUS_CONNECTED: {
        mnp_stats_t st;
        mnp_get_stats(s->mnp, &st);
        ds_compression_release(s);
        s->compression_failed = false;
        if (st.compression == 5) {
            s->mnp5_encoder = mnp5_init(ds_compressed_output, s);
            s->mnp5_decoder = mnp5_init(ds_decoded_output, s);
            if (!s->mnp5_encoder || !s->mnp5_decoder) {
                ds_compression_error(s);
                return;
            }
        }
        s->link_ready = true;
        /* As for LAPM: a successful establishment delivers none of the
         * detection-phase characters (V.42 Appendix I.3). */
        s->detect_rx_len = 0;
        event = DS_LINK_CONNECTED;
        break;
    }
    case MNP_STATUS_ESTABLISH_FAILED:
        s->link_ready = false;
        if (s->fallback_buffered) {
            s->demote_pending = true;
            s->demote_to_mnp = false;
            return;
        }
        event = DS_LINK_UNSUPPORTED;
        break;
    case MNP_STATUS_PEER_UNCONFIRMED:
        /* A valid LR already showed that the peer supports error control. */
        s->link_ready = false;
        event = DS_LINK_UNSUPPORTED;
        break;
    case MNP_STATUS_DISCONNECTED:
        s->link_ready = false;
        event = DS_LINK_DISCONNECTED;
        break;
    default:
        return;
    }
    if (s->link_event)
        s->link_event(s->link_event_ctx, event);
}

static mnp_t *ds_mnp_new(data_stack_t *s, int lr_tries, int answer_wait_ms)
{
    mnp_t *m = mnp_init(s->calling_party,
                        s->mnp_framing_mode ? s->mnp_framing_mode : DS_MNP_SERVICE_CLASS,
                        s->line_bit_rate,
                        ds_v42_get_frame, ds_v42_put_frame, ds_mnp_status, s);

    if (m) {
        mnp_set_establish_limit(m, lr_tries, answer_wait_ms);
        mnp_set_compression(m, s->mnp5_offer);
        if (s->mnp_confirm_peer)
            mnp_require_peer_confirmation(m);
    }
    return m;
}

int ds_init_mnp(data_stack_t *s, bool calling_party, int line_bit_rate, int answer_wait_ms,
                ds_pull_byte_fn pull, void *pull_ctx,
                ds_push_byte_fn push, void *push_ctx,
                ds_link_event_fn link_event, void *link_event_ctx)
{
    ds_init(s, DS_FRAMING_MNP, pull, pull_ctx, push, push_ctx);
    s->calling_party = calling_party;
    s->link_event = link_event;
    s->link_event_ctx = link_event_ctx;
    s->line_bit_rate = (line_bit_rate > 0)  ?  line_bit_rate  :  2400;
    s->mnp = ds_mnp_new(s, DS_MNP_LR_TRIES_DIRECT,
                        answer_wait_ms > 0  ?  answer_wait_ms  :  DS_MNP_ANSWER_WAIT_MS);
    return s->mnp  ?  0  :  -1;
}

int ds_set_mnp5(data_stack_t *s, bool enable)
{
    if (!s || s->link_ready) return -1;
    if (s->mnp && mnp_set_compression(s->mnp, enable) != 0) return -1;
    s->mnp5_offer = enable;
    return 0;
}

void ds_set_alternative(data_stack_t *s, bool enable)
{
    s->alternative_ok = enable;
    if (s->framing != DS_FRAMING_V42)
        return;
    if (enable  &&  !s->calling_party  &&  !s->mnp) {
        /* The LR watch: an answerer that never transmits until it hears one,
         * with no timeout of its own -- V.42's T400 owns the verdict. */
        s->mnp = ds_mnp_new(s, 0, 0);
    } else if (!enable  &&  s->mnp) {
        mnp_free(s->mnp);
        s->mnp = NULL;
    }
}

void ds_set_mnp_framing_mode(data_stack_t *s, int mode)
{
    s->mnp_framing_mode = mode;
    /* An MNP entity that has not run yet takes the new offer. */
    if (s->mnp && s->framing == DS_FRAMING_MNP) {
        mnp_free(s->mnp);
        s->mnp = ds_mnp_new(s, DS_MNP_LR_TRIES_DIRECT,
                            s->calling_party ? 0 : DS_MNP_ANSWER_WAIT_MS);
    } else if (s->mnp) {
        mnp_free(s->mnp);
        s->mnp = ds_mnp_new(s, 0, 0);
    }
}

/* Detection found no V.42 peer.  With the alternative allowed, the originator
 * now tries MNP (and the answerer answers the LR it has seen).  Otherwise, or
 * when MNP fails too, and +ES said that is acceptable: continue as a plain
 * async modem.  Same line rate, same callbacks, no error control. */
static void ds_demote(data_stack_t *s)
{
    int rate = s->line_bit_rate;

    s->demote_pending = false;
    if (s->demote_to_mnp) {
        s->demote_to_mnp = false;
        if (s->v42) {
            v42_free(s->v42);
            s->v42 = NULL;
        }
        ds_compression_release(s);
        if (!s->mnp)
            s->mnp = ds_mnp_new(s, DS_MNP_LR_TRIES_AFTER_V42, 0);
        if (!s->mnp) {
            if (s->link_event)
                s->link_event(s->link_event_ctx, DS_LINK_ERROR);
            return;
        }
        s->framing = DS_FRAMING_MNP;
        if (s->link_event)
            s->link_event(s->link_event_ctx, DS_LINK_ALTERNATIVE);
        return;
    }
    ds_release(s);
    s->framing = DS_FRAMING_V14;
    s->tx_shift = 0;
    s->tx_bits = 0;
    s->tx_mark_bits = 0;
    /* The receive assembler kept running through detection: keep its
     * character phase rather than re-hunting mid-character. */
    s->fallback_buffered = false;
    ds_set_v14_rates(s, rate, rate);
    if (s->link_event)
        s->link_event(s->link_event_ctx, DS_LINK_FALLBACK);
    /* After the fallback event, so CONNECT reaches the DTE first. */
    for (int i = 0; i < s->detect_rx_len; i++) {
        if (s->push)
            s->push(s->push_ctx, s->detect_rx[i]);
        s->rx_chars++;
    }
    s->detect_rx_len = 0;
}

bool ds_link_is_ready(const data_stack_t *s)
{
    return s && ((s->framing != DS_FRAMING_V42 && s->framing != DS_FRAMING_MNP)
                 || s->link_ready);
}

void ds_stop_link(data_stack_t *s)
{
    if (s && s->v42)
        v42_stop(s->v42);
    else if (s && s->mnp && s->framing == DS_FRAMING_MNP)
        mnp_stop(s->mnp);
}

void ds_suspend_link(data_stack_t *s)
{
    if (!s)
        return;
    if (s->v42)
        v42_suspend(s->v42);
    s->suspended = true;
}

void ds_resume_link(data_stack_t *s, int line_bit_rate)
{
    if (!s || !s->suspended)
        return;
    s->suspended = false;
    if (s->v42) {
        v42_resume(s->v42, line_bit_rate);
    } else if (s->mnp) {
        /* MNP has no suspend procedure: its sequence state is intact, and
           anything lost in the hold is retransmitted. */
        if (line_bit_rate > 0) {
            s->line_bit_rate = line_bit_rate;
            mnp_set_bit_rate(s->mnp, line_bit_rate);
        }
    } else {
        /* V.14: a character cut off by the hold is lost; resynchronise on
           the next start bit. */
        ds_reset(s);
        if (line_bit_rate > 0)
            s->line_bit_rate = line_bit_rate;
    }
}

void ds_set_line_bit_rate(data_stack_t *s, int line_bit_rate)
{
    if (!s  ||  line_bit_rate <= 0)
        return;
    s->line_bit_rate = line_bit_rate;
    if (s->v42)
        v42_set_bit_rate(s->v42, line_bit_rate);
    if (s->mnp)
        mnp_set_bit_rate(s->mnp, line_bit_rate);
}

void ds_line_restored(data_stack_t *s, int line_bit_rate)
{
    if (!s)
        return;
    ds_set_line_bit_rate(s, line_bit_rate);
    if (s->mnp  &&  s->framing == DS_FRAMING_MNP)
        mnp_line_restored(s->mnp);
}

bool ds_link_is_suspended(const data_stack_t *s)
{
    return s && s->suspended;
}

void ds_reset(data_stack_t *s)
{
    s->tx_shift = 0;
    s->tx_bits = 0;
    s->tx_mark_bits = 0;
    s->tx_rate_accum = 0;
    s->rx_hunting = 1;
    s->rx_shift = 0;
    s->rx_bits = 0;
    s->detect_rx_len = 0;
    s->link_ready = false;
    s->rx_busy = false;
    ds_compression_release(s);
    s->compression_failed = false;
    if (s->v42)
        v42_restart(s->v42);
    if (s->mnp && s->framing == DS_FRAMING_MNP) {
        mnp_free(s->mnp);
        s->mnp = ds_mnp_new(s, DS_MNP_LR_TRIES_DIRECT,
                            s->calling_party ? 0 : DS_MNP_ANSWER_WAIT_MS);
    }
}

void ds_set_v14_rates(data_stack_t *s, int dte_bit_rate, int line_bit_rate)
{
    if (dte_bit_rate <= 0 || line_bit_rate <= 0) {
        dte_bit_rate = 1;
        line_bit_rate = 1;
    }
    s->dte_bit_rate = dte_bit_rate;
    s->line_bit_rate = line_bit_rate;
    s->tx_rate_accum = 0;
}

/* Number of synchronous line bits allocated to the next 8N1 character.
 * V.14 can reduce a character from 10 to 9 bits by deleting its stop bit.
 * Ratios requiring fewer than 9 bits cannot be represented; the DTE queue
 * must provide the remaining rate buffering/flow control. */
static int ds_v14_character_line_bits(data_stack_t *s)
{
    uint64_t scaled;
    uint64_t bits;

    scaled = s->tx_rate_accum + 10u*(uint64_t)s->line_bit_rate;
    bits = scaled/(uint64_t)s->dte_bit_rate;
    s->tx_rate_accum = scaled%(uint64_t)s->dte_bit_rate;
    if (bits < 9)
        bits = 9;
    if (bits > 1000000)
        bits = 1000000;
    return (int)bits;
}

/* Load the next DTE byte into the TX shift register. Returns 0 if no byte
 * was pending. */
static int ds_tx_load(data_stack_t *s)
{
    int byte;

    if (!s->pull)
        return 0;
    byte = s->pull(s->pull_ctx);
    if (byte < 0)
        return 0;

    if (s->framing == DS_FRAMING_V14) {
        int line_bits = ds_v14_character_line_bits(s);

        /* start(0), data LSB-first: 9 fixed bits, bit 0 first.  The stop
         * mark and any rate-adaptation marks follow from tx_mark_bits. */
        s->tx_shift = (uint16_t) ((unsigned) (byte & 0xFF) << 1);
        s->tx_bits = 9;
        s->tx_mark_bits = line_bits - 9;
        if (s->tx_mark_bits == 0)
            s->tx_deleted_stop_bits++;
        else if (s->tx_mark_bits > 1)
            s->tx_extra_mark_bits += (uint64_t)(s->tx_mark_bits - 1);
    } else {
        s->tx_shift = (uint16_t) (byte & 0xFF);
        s->tx_bits = 8;
    }
    s->tx_chars++;
    return 1;
}

/* Opt-in wire diagnostic, paired with DS_RX_BIT_DUMP: the error-control
   transmit bit stream (V.42 or MNP), one ASCII '0'/'1' per bit.  It includes
   credentials; use only test accounts. */
static FILE *ds_tx_bit_dump(void)
{
    static FILE *f;
    static bool tried;

    if (!tried)
    {
        const char *path = getenv("DS_TX_BIT_DUMP");

        tried = true;
        if (path && *path)
            f = fopen(path, "w");
    }
    return f;
}

static void ds_tx_bit_dump_put(FILE *f, int bit)
{
    static unsigned n;

    if (!f)
        return;
    fputc(bit ? '1' : '0', f);
    /* As the receive dump: a server stopped by a signal flushes nothing. */
    if ((++n & 8191) == 0)
        fflush(f);
}

static int ds_tx_get_bit_impl(data_stack_t *s)
{
    int bit;

    if (s->demote_pending)
        ds_demote(s);

    if (s->framing == DS_FRAMING_V42)
    {
        FILE *dump = ds_tx_bit_dump();

        /* The DTE drains in its own time: look for clearance every so often
           on the line clock (a room() call takes the queue's lock). */
        if (s->rx_room  &&  (++s->rx_room_poll & 63) == 0)
            ds_rx_flow_check(s);
        bit = s->v42 ? v42_tx_bit(s->v42) : 1;
        /* Detection can conclude inside that call (T400 runs on the bit
           clock).  The bit it then returns belongs to an entity that has just
           given up -- a lone 0 that a non-error-correcting peer reads as a
           start bit and delivers as 0xFF before the first real character.
           V.42 7.2.1.3: the answerer sends marks until detection ends. */
        if (s->demote_pending)
            bit = 1;
        ds_tx_bit_dump_put(dump, bit);
        return bit;
    }
    if (s->framing == DS_FRAMING_MNP)
    {
        FILE *dump = ds_tx_bit_dump();

        if (s->rx_room  &&  (++s->rx_room_poll & 63) == 0)
            ds_rx_flow_check(s);
        bit = s->mnp ? mnp_tx_bit(s->mnp) : 1;
        /* Falling back to V.14 from inside that call: mark, as for V.42. */
        if (s->demote_pending)
            bit = 1;
        ds_tx_bit_dump_put(dump, bit);
        return bit;
    }
    if (s->framing == DS_FRAMING_V14 && s->tx_bits == 0
        && s->tx_mark_bits > 0) {
        s->tx_mark_bits--;
        return 1;
    }
    if (s->tx_bits == 0 && !ds_tx_load(s)) {
        /* Idle: async lines rest at mark; RAW keeps the legacy
         * "no data" signal so the caller can transmit silence. */
        return (s->framing == DS_FRAMING_V14) ? 1 : DS_TX_NO_DATA;
    }
    bit = s->tx_shift & 1;
    s->tx_shift >>= 1;
    s->tx_bits--;
    return bit;
}

bool ds_tx_between_characters(const data_stack_t *s)
{
    return s->framing == DS_FRAMING_V14 && s->tx_bits == 0;
}

static void (*wire_observer)(data_stack_t *, int, int);
void ds_set_wire_observer(void (*observer)(data_stack_t *, int, int))
{
    wire_observer = observer;
}
int ds_tx_get_bit(data_stack_t *s)
{
    int bit = ds_tx_get_bit_impl(s);
    if (wire_observer) wire_observer(s, 1, bit);
    return bit;
}

/* DS_RX_BIT_DUMP names a file to receive the data-mode receive bit stream, one
   ASCII '0'/'1' per bit, before any framing interprets it.  V.42's detection
   phase is a bit pattern (V.42 Table 1: ODP, then 8-16 ones), so when
   detection reports an unsupported peer this is the only way to tell a peer
   that never sent ODP from a receiver that mangled it. */
static FILE *ds_rx_bit_dump(void)
{
    static FILE *f;
    static int tried;

    if (!tried) {
        const char *path = getenv("DS_RX_BIT_DUMP");

        tried = 1;
        if (path && *path)
            f = fopen(path, "w");
    }
    return f;
}

/* V.14 start-stop character assembly.  Returns the completed character, or
 * -1.  V.14 transmitters may delete stop bits under overspeed, so a 0 in the
 * stop-bit position is the start bit of the next character, not a framing
 * error. */
static int ds_v14_rx_bit(data_stack_t *s, int bit)
{
    int ch;

    if (s->rx_hunting) {
        if (bit == 0) {
            /* start bit */
            s->rx_hunting = 0;
            s->rx_shift = 0;
            s->rx_bits = 0;
        }
        return -1;
    }
    if (s->rx_bits < 8) {
        s->rx_shift |= (uint8_t) (bit << s->rx_bits);
        s->rx_bits++;
        return -1;
    }
    ch = s->rx_shift;
    if (bit == 1) {
        s->rx_hunting = 1;
    } else {
        s->rx_deleted_stop_bits++;
        s->rx_hunting = 0;
        s->rx_shift = 0;
        s->rx_bits = 0;
    }
    return ch;
}

void ds_rx_put_bit(data_stack_t *s, int bit)
{
    if (wire_observer) wire_observer(s, 0, bit);
    FILE *dump = ds_rx_bit_dump();
    int ch;

    if (s->demote_pending)
        ds_demote(s);

    if (dump) {
        static unsigned n;
        fputc((bit == 1) ? '1' : ((bit == 0) ? '0' : 'x'), dump);
        /* Not per bit: 16800 flushes a second in the media thread is the
           same kind of stall the SPAN_LOG_FLOW warning is about. */
        if ((++n & 8191) == 0)
            fflush(dump);
    }
    if (bit != 0 && bit != 1) {
        s->rx_invalid_bits++;
        s->rx_hunting = 1;
        s->rx_shift = 0;
        s->rx_bits = 0;
        return;
    }
    bit &= 1;

    if (s->framing == DS_FRAMING_V42) {
        /* V.42 Appendix I.3 b): while detection may still fall back, keep
         * the start-stop characters too.  A non-error-correcting peer has
         * already told its DTE to go ahead (Appendix I.2), so what it sends
         * inside T400 is user data; option a) discarded it. */
        if (s->fallback_buffered && !s->link_ready) {
            ch = ds_v14_rx_bit(s, bit);
            if (ch >= 0) {
                if (s->detect_rx_len < (int) sizeof(s->detect_rx))
                    s->detect_rx[s->detect_rx_len++] = (uint8_t) ch;
                else
                    s->detect_rx_dropped++;
            }
        }
        /* V.42 7.2.1.3: the answerer's detection also ends on an
         * alternative-procedure frame; the LR watch sees the same bits. */
        if (s->mnp && !s->link_ready)
            mnp_rx_bit(s->mnp, bit);
        if (s->v42)
            v42_rx_bit(s->v42, bit);
        /* The answerer's T400 has run on received bits (ds_arm_t400): end it
           now.  A no-op once detection is over. */
        if (s->rx_t400_bits > 0  &&  --s->rx_t400_bits == 0  &&  s->v42) {
            v42_set_t400(s->v42, 1);
            v42_restart_t400(s->v42);
            v42_set_t400(s->v42, s->t400_ms + DS_T400_TX_BACKSTOP_MS);
        }
        return;
    }

    if (s->framing == DS_FRAMING_MNP) {
        /* Until MNP is up the peer may be a plain async modem, and what it
         * sends is user data to keep for the fallback (Appendix I.3 b)). */
        if (s->fallback_buffered && !s->link_ready) {
            ch = ds_v14_rx_bit(s, bit);
            if (ch >= 0) {
                if (s->detect_rx_len < (int) sizeof(s->detect_rx))
                    s->detect_rx[s->detect_rx_len++] = (uint8_t) ch;
                else
                    s->detect_rx_dropped++;
            }
        }
        if (s->mnp)
            mnp_rx_bit(s->mnp, bit);
        return;
    }

    if (s->framing == DS_FRAMING_RAW) {
        s->rx_shift |= (uint8_t) (bit << s->rx_bits);
        if (++s->rx_bits == 8) {
            if (s->push)
                s->push(s->push_ctx, s->rx_shift);
            s->rx_chars++;
            s->rx_shift = 0;
            s->rx_bits = 0;
        }
        return;
    }

    /* V.14 */
    ch = ds_v14_rx_bit(s, bit);
    if (ch >= 0) {
        if (s->push)
            s->push(s->push_ctx, (uint8_t) ch);
        s->rx_chars++;
    }
}

void ds_tx_fill_bytes(data_stack_t *s, uint8_t *out, int len)
{
    for (int i = 0; i < len; i++) {
        uint8_t byte = 0;

        for (int b = 0; b < 8; b++) {
            int bit = ds_tx_get_bit(s);

            if (bit == DS_TX_NO_DATA)
                bit = 0;
            byte |= (uint8_t) ((bit & 1) << b);
        }
        out[i] = byte;
    }
}

void ds_rx_push_bytes(data_stack_t *s, const uint8_t *in, int len)
{
    for (int i = 0; i < len; i++) {
        for (int b = 0; b < 8; b++)
            ds_rx_put_bit(s, (in[i] >> b) & 1);
    }
}
