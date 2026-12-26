/*
 * SpanDSP - a series of DSP components for telephony
 *
 * private/v32bis.h - ITU V.32bis modem
 *
 * Written by Steve Underwood <steveu@coppice.org>
 *
 * Copyright (C) 2008 Steve Underwood
 *
 * All rights reserved.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License version 2.1,
 * as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

/* V.32bis SUPPORT IS A WORK IN PROGRESS - NOT YET FUNCTIONAL! */

#if !defined(_SPANDSP_PRIVATE_V32BIS_H_)
#define _SPANDSP_PRIVATE_V32BIS_H_

extern const complexf_t v32bis_constellation[16];

/*! The tone detector window, in samples.  20 samples is 6 symbol intervals at
    2400 baud and 8000 samples/s, which is short enough to time a reversal to
    within a symbol or two and long enough to be coherent. */
#define V32BIS_TONE_WINDOW  20

/*! The transmit reference FIFO the echo canceller subtracts from the receive
    stream, in samples.  A power of two, and long enough that a caller which
    runs the transmit and receive sides a block or two out of step still
    hands the canceller the sample that produced the echo. */
#define V32BIS_ECHO_REF_LEN 2048

/*! The chunk the receive path copies at a time, so a const input block can be
    echo cancelled in place. */
#define V32BIS_ECHO_BLOCK   256

/*!
    V.32bis modem descriptor. This defines the working state for a single instance
    of a V.32bis modem.
*/
/*!
    One coherent sliding-window tone detector.  Two disjoint windows of the
    mixed signal are compared, so a 180 degree phase reversal shows as their
    dot product going negative, and the instant of the reversal is recovered
    from where the leading window's magnitude dipped.
*/
typedef struct
{
    float dphase;
    float phase;
    complexf_t ring[2*V32BIS_TONE_WINDOW];
    float mag_hist[2*V32BIS_TONE_WINDOW];
    int32_t pos;
    complexf_t s1;
    complexf_t s2;
    float mag;
    float peak;
    int32_t hold_until;
    bool reversal;
    int32_t reversal_sample;
} v32bis_tone_det_t;

struct v32bis_state_s
{
    /*! \brief The bit rate of the modem. Valid values are 1200 and 2400. */
    int bit_rate;
    /*! \brief True is this is the calling side modem. */
    bool calling_party;

    v17_rx_state_t rx;
    v17_tx_state_t tx;
    modem_echo_can_segment_state_t *ec;
    /* ITU-T V.32bis is full duplex on a 2-wire line, so the near end hybrid
       returns our own transmit into our own receiver.  The transmit samples
       are queued here as they go out and consumed one per received sample. */
    bool echo_can_enabled;
    int16_t echo_ref[V32BIS_ECHO_REF_LEN];
    /* One bit per reference sample: was the far end known to be silent when
       this sample went out?  Clause 6 Note 3's training sequence is the only
       place that is true, and it is what lets the canceller adapt quickly. */
    uint8_t echo_ref_quiet[V32BIS_ECHO_REF_LEN];
    int32_t echo_ref_in;
    int32_t echo_ref_out;
    int32_t echo_ref_count;
    double echo_in_power;
    double echo_out_power;
    int32_t echo_samples;

    uint16_t permitted_rates_signal;
    /*! Reserved Table 5 bits (B13/B14) ORed into transmitted rate signals. */
    uint16_t tx_rate_extension;
    /*! Probe: accept MICA's V.32terbo R3 and answer with a matching E. */
    bool probe_terbo;
    /*! Probe only: transmit the V.32terbo 512-point constellation (19200 bit/s) after E. */
    bool terbo_tx;
    complexf_t terbo_table[512];
    uint16_t tx_e_word_override;

    /* One §5.2 conditioning sequence, two identical Table 5 words and one
       Table 6 word.  Later reactive phases refill this buffer rather than
       duplicating the V.17 pulse shaper. */
    /* S, S-bar, the longest TRN 5.2.3 allows, two R words and E. */
    uint8_t startup_tx_symbols[256 + 16 + 8192 + 16 + 8];
    int startup_tx_symbol_count;
    int startup_tx_symbol_pos;
    int startup_rx_symbol_count;

    int startup_rx_stage;
    complexf_t startup_rx_acq[64];
    int startup_rx_acq_count;
    /*! The same S window at the other T/2 sampling phase. */
    complexf_t startup_rx_acq_alt[64];
    int startup_rx_acq_alt_count;
    complexf_t startup_rx_gain;
    int startup_rx_sbar_run;
    int startup_rx_sbar_remaining;
    uint32_t startup_rx_trn_reg;
    int startup_rx_trn_pos;
    int startup_rx_trn_diff;
    uint8_t startup_rx_word_states[8];
    int startup_rx_word_pos;
    uint16_t startup_rx_first_r;
    int startup_rx_b1_pos;
    uint32_t startup_rx_b1_reg;
    int startup_rx_b1_diff;
    int startup_rx_b1_convolution;
    /* The other reading of where B1's differential encoder starts (see
       startup_b1_symbol()), and the vote between the two. */
    int startup_rx_b1_diff_alt;
    int startup_rx_b1_convolution_alt;
    int startup_rx_b1_votes;
    int startup_rx_b1_voted;
    /* ITU-T V.32bis 6.  The reactive start-up machine.  v32bis_prepare_startup_tx()
       still queues one self-contained burst for the offline harnesses; when
       v32bis_start_startup() is used instead, these drive the clause 6
       call/answer exchange, and each transmit phase is generated only when the
       events it waits on have arrived. */
    /* ITU-T V.32bis 6.1/6.2 tone phases.  One sliding-window coherent
       detector per tone the role has to watch: 600 and 3000 Hz for the call
       modem, 1800 Hz for the answer modem. */
    v32bis_tone_det_t tone[3];
    bool tone_phase_active;
    int tone_which;
    int tone_present_run;
    /* 5.3's rate signal, framed by sliding along a continuous decode once
       the minimum TRN has passed (see v32bis_startup_symbol_sink()). */
    uint32_t startup_rx_slide_bits;
    int startup_rx_slide_count;
    /* Received power during the clause 6 tone phases, so tone presence is
       measured against the signal it sits in. */
    float tone_watch_pow;
    int tone_drop_run;
    int reversals_seen;
    int32_t tx_symbol_index;
    int32_t tx_transition_at;
    int32_t tx_phase_start_symbol;
    /*! True while the transmit symbol source is refilling: a phase entered
        there starts on the symbol being emitted now, one entered from the
        receive path on the next one. */
    bool tx_in_symbol_source;
    int32_t tone_counter_start;
    int32_t tone_transition_symbol;
    /*! The far end's AA level as the answer modem's tone phase ended. */
    float tone_phase_aa_peak;
    /*! A rate signal has been received in this start-up, so any further AC
        from the answer modem is a 7.2 retrain (the call modem's watch). */
    bool startup_far_rate_seen;
    int32_t rx_sample_count;

    bool reactive_startup;
    int tx_phase;
    int tx_step;
    uint16_t tx_word;
    uint32_t tx_trn_reg;
    int tx_trn_diff;
    /* ITU-T V.32bis 6, Note 3.  The optional echo canceller training
       sequence, sent immediately before a receiver conditioning signal at
       the two points in clause 6 where the far end is known to be silent. */
    int ec_train_symbols;
    int ec_train_remaining;
    uint32_t ec_train_reg;
    bool tx_far_end_quiet;
    bool echo_fast_adapt;
    /* Short term power of the transmit reference and of the received signal,
       for the double talk test that gates the fast step. */
    double echo_ref_pow;
    double echo_rx_pow;
    int nt_symbols;
    int mt_symbols;
    int rx_hold_symbols;
    uint16_t rx_repeat_word;
    bool rx_s_event_sent;
    bool tx_released;

    /* ITU-T V.32bis 8.  Rate renegotiation, which changes the data
       signalling rate without retraining, so none of the receiver's trained
       state is disturbed by it. */
    bool reneg_cleared;
    int32_t reneg_clear_start_symbol;
    bool reneg_active;
    bool reneg_initiator;
    int reneg_local_rates;
    int reneg_remote_rates;
    int reneg_selected_rate;
    int reneg_count;
    uint16_t reneg_tx_word;
    int32_t reneg_r_start_symbol;
    bool reneg_r_seen;
    bool reneg_far_preamble;
    int reneg_preamble_run;
    float reneg_watch_pow;
    /* The data receiver's carrier frequency as it stood when the current
       candidate preamble run began (see v32bis_reneg_watch()). */
    int32_t reneg_rate_snap;
    /* Framing the rate signal after a preamble.  There is no S here to pin
       the word boundary to; what pins it is the 180 degree reversal 8
       symbol intervals before the preamble ends. */
    uint32_t reneg_rx_reg;
    int reneg_rx_diff;
    bool reneg_pre_done;
    bool reneg_pre_have;
    int reneg_pre_last;
    int reneg_pre_tail;
    uint8_t reneg_word_states[8];
    int reneg_word_pos;
    int rx_b1_target;

    int startup_remote_rates;
    int startup_selected_rate;
    bool startup_complete;

    /* ITU-T V.32bis clause 7 retrain.  The tone phases schedule transmit
       symbols off received sample instants, so a retrain taken from data mode
       needs both clocks as they stand on the line: every sample handed to
       v32bis_tx() and v32bis_rx() since v32bis_restart(). */
    int64_t tx_line_samples;
    int64_t rx_line_samples;
    /* Samples for which the far end's retrain tone (7.1: 600 or 3000 Hz;
       7.2: 1800 Hz) has been continuously present in data mode. */
    int retrain_tone_run;
    int retrain_count;
    /* Retrains this end has started on lost reception (7.1/7.2). */
    int loss_retrains;
    /*! Samples in data with the line signal present but the V.17 receiver
        out of normal operation (it dropped carrier and was restarted). */
    int deaf_samples;
    /* The first conditioning signal's TRN is extended by trn_ec_symbols and
       trains the echo canceller; tx_cond_count counts conditionings sent. */
    int trn_ec_symbols;
    int tx_cond_count;
    bool tx_cond_quiet;

    /*! \brief Error and flow logging control */
    logging_state_t logging;
};

#endif
/*- End of file ------------------------------------------------------------*/
