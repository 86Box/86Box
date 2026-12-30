/*
 * SpanDSP - a series of DSP components for telephony
 *
 * v34.h - ITU V.34 modem
 *
 * Written by Steve Underwood <steveu@coppice.org>
 *
 * Copyright (C) 2009 Steve Underwood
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

/*! \file */

/*! \page v34_page The V.34 modem
\section v34_page_sec_1 What does it do?

\section v34__page_sec_2 How does it work?
*/

#if !defined(_SPANDSP_V34_H_)
#define _SPANDSP_V34_H_

#if defined(SPANDSP_USE_FIXED_POINT)
#define V34_CONSTELLATION_SCALING_FACTOR        512.0
#else
#define V34_CONSTELLATION_SCALING_FACTOR        1.0
#endif

enum v34_supported_bit_rates_e
{
    V34_SUPPORT_2400  = 0x0001,
    V34_SUPPORT_4800  = 0x0002,
    V34_SUPPORT_7200  = 0x0004,
    V34_SUPPORT_9600  = 0x0008,
    V34_SUPPORT_12000 = 0x0010,
    V34_SUPPORT_14400 = 0x0020,
    V34_SUPPORT_16800 = 0x0040,
    V34_SUPPORT_19200 = 0x0080,
    V34_SUPPORT_21600 = 0x0100,
    V34_SUPPORT_24000 = 0x0200,
    V34_SUPPORT_26400 = 0x0400,
    V34_SUPPORT_28800 = 0x0800,
    V34_SUPPORT_31200 = 0x1000,
    V34_SUPPORT_33600 = 0x2000
};

enum v34_half_duplex_modes_e
{
    /* Make this the source side modem in the half-duplex exchange */
    V34_HALF_DUPLEX_SOURCE,
    /* Make this the recipient side modem in the half-duplex exchange */
    V34_HALF_DUPLEX_RECIPIENT,
    /* Start control channel operation */
    V34_HALF_DUPLEX_CONTROL_CHANNEL,
    /* Start primary channel operation in the current source/recipient mode */
    V34_HALF_DUPLEX_PRIMARY_CHANNEL,
    /* Stop transmission */
    V34_HALF_DUPLEX_SILENCE
};

/*!
    V.34 modem descriptor. This defines the working state for a single instance
    of a V.34 modem.
*/
typedef struct v34_state_s v34_state_t;

typedef struct
{
    bool support_2743;
    bool support_2800;
    bool support_3429;
    bool support_3000_low;
    bool support_3000_high;
    bool support_3200_low;
    bool support_3200_high;
    bool rate_3429_allowed;
    bool support_power_reduction;
    uint8_t max_baud_rate_difference;
    bool from_cme_modem;
    bool support_1664_point_constellation;
    uint8_t tx_clock_source;
    bool acknowledge_info0d;
    uint8_t raw_26_27;
    uint8_t info0d_nominal_power_code;
    uint8_t info0d_max_power_code;
    bool info0d_power_measured_at_codec_output;
    bool info0d_pcm_alaw;
    bool info0d_upstream_3429_support;
    uint8_t info0d_reserved_41;
    bool info0d_extensions_valid;
} v34_v90_info0a_t;

typedef struct
{
    int md;
    int u_info;
    int upstream_symbol_rate_code;
    int downstream_rate_code;
    int freq_offset;
    uint8_t raw_12_17;
    uint8_t raw_32_33;
    uint16_t raw_40_49;
} v34_v90_info1a_t;

typedef struct
{
    bool use_high_carrier;
    int pre_emphasis;
    int max_bit_rate;
} v34_v90_info1d_baud_rate_parms_t;

typedef struct
{
    int power_reduction;
    int additional_power_reduction;
    int md;
    int freq_offset;
    v34_v90_info1d_baud_rate_parms_t rate_data[6];
} v34_v90_info1d_t;

/*! V.34 Table 20 directional rate offer.  Rates are N*2400 bit/s with
    N in 1..14; mask bit N-1 enables that rate. */
typedef struct
{
    int max_rate_a_to_c;
    int max_rate_c_to_a;
    uint16_t signalling_rate_mask;
    bool asymmetric_rates_allowed;
} v34_mp_rate_offer_t;

#if defined(__cplusplus)
extern "C"
{
#endif

/*! Process a block of received V.34 modem audio samples.
    \brief Process a block of received V.34 modem audio samples.
    \param s The modem context.
    \param amp The audio sample buffer.
    \param len The number of samples in the buffer.
    \return The number of samples unprocessed. */
SPAN_DECLARE(int) v34_rx(v34_state_t *s, const int16_t amp[], int len);

/*! Fake processing of a missing block of received V.34 modem audio samples.
    (e.g due to packet loss).
    \brief Fake processing of a missing block of received V.34 modem audio samples.
    \param s The modem context.
    \param len The number of samples to fake.
    \return The number of samples unprocessed. */
SPAN_DECLARE(int) v34_rx_fillin(v34_state_t *s, int len);

/*! Get a snapshot of the current equalizer coefficients.
    \brief Get a snapshot of the current equalizer coefficients.
    \param coeffs The vector of complex coefficients.
    \return The number of coefficients in the vector. */
#if defined(SPANDSP_USE_FIXED_POINT)
SPAN_DECLARE(int) v34_equalizer_state(v34_state_t *s, complexi16_t **coeffs);
#else
SPAN_DECLARE(int) v34_equalizer_state(v34_state_t *s, complexf_t **coeffs);
#endif

/*! Get the current received carrier frequency.
    \param s The modem context.
    \return The frequency, in Hertz. */
SPAN_DECLARE(float) v34_rx_carrier_frequency(v34_state_t *s);

/*! Get the current symbol timing correction since startup.
    \param s The modem context.
    \return The correction. */
SPAN_DECLARE(float) v34_rx_symbol_timing_correction(v34_state_t *s);

/*! Get a current received signal power.
    \param s The modem context.
    \return The signal power, in dBm0. */
SPAN_DECLARE(float) v34_rx_signal_power(v34_state_t *s);

/*! Set the power level at which the carrier detection will cut in
    \param s The modem context.
    \param cutoff The signal cutoff power, in dBm0. */
SPAN_DECLARE(void) v34_rx_set_signal_cutoff(v34_state_t *s, float cutoff);

/*! Set a handler routine to process QAM status reports
    \param s The modem context.
    \param handler The handler routine.
    \param user_data An opaque pointer passed to the handler routine. */
SPAN_DECLARE(void) v34_set_qam_report_handler(v34_state_t *s, qam_report_handler_t handler, void *user_data);

/* Recovered T/2 eye: callback(input, equalized, phase), phase 0 at the
   receiver decision instant, phase 1 halfway between decisions. Read-only. */
SPAN_DECLARE(void) v34_set_eye_report_handler(v34_state_t *s, qam_report_handler_t handler, void *user_data);

/*! Generate a block of V.34 modem audio samples.
    \brief Generate a block of V.34 modem audio samples.
    \param s The modem context.
    \param amp The audio sample buffer.
    \param len The number of samples to be generated.
    \return The number of samples actually generated. */
SPAN_DECLARE(int) v34_tx(v34_state_t *s, int16_t amp[], int len);

/*! Adjust a V.34 modem transmit context's power output.
    \brief Adjust a V.34 modem transmit context's output power.
    \param s The modem context.
    \param power The power level, in dBm0 */
SPAN_DECLARE(void) v34_tx_power(v34_state_t *s, float power);

/*! Report the current operating bit rate of a V.34 modem context.
    \brief Report the current operating bit rate of a V.34 modem context
    \param s The modem context.
    \return ??? */
SPAN_DECLARE(int) v34_get_current_bit_rate(v34_state_t *s);

/*! Which directional MP rate describes this modem's receive channel. */
SPAN_DECLARE(bool) v34_mp_rx_is_a_to_c(const v34_state_t *s);

/*! Change the operating mode of a V.34 half-duplex modem.
    PRIMARY_CHANNEL requests 12.6.3's four-symbol control turn-off and
    12.5's S/S-bar/PP/B1 primary start. CONTROL_CHANNEL from primary mode
    requests 12.5.3's 35 ms tail and 12.6's Sh/Sh-bar/ALT/E return using
    retained modulation parameters. These transitions complete as samples
    are generated/received; success means the request was accepted.
    Control recovery uses AC/PPh/MPh/E (12.8), not a full modem restart.
    \brief Change the operating mode of a V.34 half-duplex modem.
    \param s The modem context.
    \param mode The new mode to be selected.
    \return ??? */
SPAN_DECLARE(int) v34_half_duplex_change_mode(v34_state_t *s, int mode);

/*! Request a recipient parameter change at the next primary-to-control
    turnaround (12.6.2.3). bit_rate is the new primary ceiling in bit/s.
    Returns -1 unless in recipient primary mode with a supported ceiling. */
SPAN_DECLARE(int) v34_half_duplex_request_parameters(v34_state_t *s, int bit_rate);

/*! Initiate the 12.8.1 AC/PPh control retrain from an established HDX
    control channel. Returns -1 for other modes or unfinished exchanges. */
SPAN_DECLARE(int) v34_half_duplex_start_control_retrain(v34_state_t *s);

/*! Configure Table 23 bits 27/50 for the next MPh exchange. rate (1200 or
    2400) requests the remote transmitter's rate. Both ends must allow
    asymmetric rates; otherwise differing requests settle at 1200. */
SPAN_DECLARE(int) v34_half_duplex_set_control_rate(v34_state_t *s, int rate, bool asymmetric);
/*! Read negotiated control rates in bit/s. Returns -1 outside HDX or for
    null outputs; returns 0 rates before negotiation. */
SPAN_DECLARE(int) v34_get_hdx_control_rates(v34_state_t *s, int *tx_rate, int *rx_rate);

/*! Reinitialise an existing V.34 modem context, so it may be reused.
    \brief Reinitialise an existing V.34 modem context.
    \param s The modem context.
    \param baud_rate The baud rate of the modem. Valid values are 2400, 2743, 2800, 3000, 3200 and 3429
    \param bit_rate The bit rate of the modem. Valid values are 4800, 7200, 9600, 12000 and 14400.
    \param duplex True if this is a full duplex mode modem. Otherwise this is a half-duplex modem.
    \return 0 for OK, -1 for bad parameter */
SPAN_DECLARE(int) v34_restart(v34_state_t *s, int baud_rate, int bit_rate, bool duplex);

/*! \brief True when this modem is running V.34 clause 12 half-duplex.  A
           retrain must pass this back to v34_restart(): the role is a
           property of the call, not of the restart.
    \param s The modem context.
    \return true if half-duplex operation is NOT in use (i.e. duplex). */
SPAN_DECLARE(bool) v34_is_duplex(v34_state_t *s);

/*! True while a plain V.34 call modem is sending its own Phase 3 and hears
    nothing but that transmission coming back: V.34 11.3.1.2.4 has the answer
    modem silent then.  The window a line echo canceller trains on.
    \param s The modem context. */
SPAN_DECLARE(bool) v34_rx_hearing_own_echo(v34_state_t *s);

/*! True while this plain V.34 modem, in EITHER role, is sending its own
    Phase 3 S-bar, PP and TRN, which V.34 has the far end receive in silence:
    the answer modem's Phase 3 goes out while the call modem waits for its J,
    and 11.3.1.2.4 has the answer modem silent through the call modem's.  The
    window a line echo canceller trains on.  Unlike v34_rx_hearing_own_echo()
    it does not require the echo to be weak, so a poor hybrid is still
    trained on; the canceller's own ERLE gate rejects a window the far end
    was not silent for.
    \param s The modem context. */
SPAN_DECLARE(bool) v34_rx_line_ec_window(v34_state_t *s);

/*! The receive SNR implied by how well the last B1 matched its known
    sequence (10.1.3.1), c^2/(1-c^2) for normalized correlation c.
    \param s The modem context.
    \param snr_db The SNR, in dB.
    \return 0 once B1 has been acquired in the current data mode, else -1. */
SPAN_DECLARE(int) v34_get_b1_snr_db(v34_state_t *s, float *snr_db);

/*! Estimate a receive rate from TRN/B1 training SNR (V.34 11.4).
    This is an implementation calibration, not an ITU constellation constant.
    \param s The modem context (receive baud and receiver implementation).
    \param snr_db Training SNR in dB, not a decision-directed DATA estimate.
    \return Supported rate in bit/s, or 0 for an invalid measurement. */
SPAN_DECLARE(int) v34_rx_training_rate(v34_state_t *s, float snr_db);

/*! The rate a B1 SNR reading supports, on the table that matches the taps B1
    was measured on (V.34 11.4). */
SPAN_DECLARE(int) v34_rx_b1_training_rate(v34_state_t *s, float snr_db);

/*! Let the Phase-4 TRN SNR cap the receive rate this modem asks for in MP.
    \param s The modem context.
    \param enable True to apply it. */
SPAN_DECLARE(void) v34_set_trn_rate_selection(v34_state_t *s, bool enable);

/*! Get the Phase-4 TRN SNR this modem read when it chose its MP receive rate
    (V.34 11.4).
    \return 0 and the reading in *snr_db, or -1 if none was taken. */
SPAN_DECLARE(int) v34_get_mp_trn_snr_db(v34_state_t *s, float *snr_db);

/*! Initialise a V.34 modem context. This must be called before the first
    use of the context, to initialise its contents.
    \brief Initialise a V.34 modem context.
    \param s The modem context.
    \param baud_rate The baud rate of the modem. Valid values are 2400, 2743, 2800, 3000, 3200 and 3429
    \param bit_rate The bit rate of the modem. Valid values are 4800, 7200, 9600, 12000 and 14400.
    \param calling_party True if this is the calling modem.
    \param duplex True if this is a full duplex mode modem. Otherwise this is a half-duplex modem.
    \param get_bit The callback routine used to get the data to be transmitted.
    \param get_bit_user_data An opaque pointer, passed in calls to the gett routine.
    \param put_bit The callback routine used to get the data to be transmitted.
    \param put_bit_user_data An opaque pointer, passed in calls to the put routine.
    \return A pointer to the modem context, or NULL if there was a problem. */
SPAN_DECLARE(v34_state_t *) v34_init(v34_state_t *s,
                                     int baud_rate,
                                     int bit_rate,
                                     bool calling_party,
                                     bool duplex,
                                     span_get_bit_func_t get_bit,
                                     void *get_bit_user_data,
                                     span_put_bit_func_t put_bit,
                                     void *put_bit_user_data);

/*! Release a V.34 modem receive context.
    \brief Release a V.34 modem receive context.
    \param s The modem context.
    \return 0 for OK */
SPAN_DECLARE(int) v34_release(v34_state_t *s);

/*! Free a V.34 modem receive context.
    \brief Free a V.34 modem receive context.
    \param s The modem context.
    \return 0 for OK */
SPAN_DECLARE(int) v34_free(v34_state_t *s);

/*! Get the logging context associated with a V.34 modem context.
    \brief Get the logging context associated with a V.34 modem context.
    \param s The modem context.
    \return A pointer to the logging context */
SPAN_DECLARE(logging_state_t *) v34_get_logging_state(v34_state_t *s);

/*! Change the get_bit function associated with a V.34 modem context.
    \brief Change the get_bit function associated with a V.34 modem context.
    \param s The modem context.
    \param get_bit The callback routine used to get the data to be transmitted.
    \param user_data An opaque pointer. */
SPAN_DECLARE(void) v34_set_get_bit(v34_state_t *s, span_get_bit_func_t get_bit, void *user_data);

/*! Test hook: set up the Phase 3 transmitter as a call modem would on
    receiving an INFO1a with these values (V.34 Table 16 bits 37:39, 25, 12:14,
    26:29), without running Phase 2. */
SPAN_DECLARE(void) v34_tx_phase3_from_info1a(v34_state_t *s, int baud_rate, int high_carrier,
                                             int power_reduction, int preemphasis);

/*! Change the get_aux_bit function associated with a V.34 modem context.
    \brief Change the get_aux_bit function associated with a V.34 modem context.
    \param s The modem context.
    \param get_bit The callback routine used to get the aux. data to be transmitted.
    \param user_data An opaque pointer. */
SPAN_DECLARE(void) v34_set_get_aux_bit(v34_state_t *s, span_get_bit_func_t get_bit, void *user_data);

/*! Change the put_bit function associated with a V.34 modem context.
    \brief Change the put_bit function associated with a V.34 modem context.
    \param s The modem context.
    \param put_bit The callback routine used to process the data received.
    \param user_data An opaque pointer. */
SPAN_DECLARE(void) v34_set_put_bit(v34_state_t *s, span_put_bit_func_t put_bit, void *user_data);

/*! Change the put_aux_bit function associated with a V.34 modem context.
    \brief Change the put_aux_bit function associated with a V.34 modem context.
    \param s The modem context.
    \param put_bit The callback routine used to process the aux data received.
    \param user_data An opaque pointer. */
SPAN_DECLARE(void) v34_set_put_aux_bit(v34_state_t *s, span_put_bit_func_t put_bit, void *user_data);

/*! Set a callback for descrambled V.90 analogue-side Phase 4 CP bits.
    This callback is active only for a V.90 digital answerer. */
SPAN_DECLARE(void) v34_set_put_phase4_bit(v34_state_t *s,
                                          span_put_bit_func_t put_bit,
                                          void *user_data);

/*! Reject only the current V.90 Phase 4 CP decode hypothesis and resume
    preamble acquisition without restarting carrier/equalizer training. */
SPAN_DECLARE(void) v34_reject_v90_phase4_hypothesis(v34_state_t *s);

/*! Check if the V.34 modem has entered the primary channel phase (Phase 3/4
    or data mode).  During Phase 2, both sides share the same 1200 Hz carrier,
    so an external echo canceller would cancel the far-end signal.  After this
    returns true, TX and RX use separated carriers and echo cancellation is safe.
    \param s The modem context.
    \return true when the primary channel is active. */
SPAN_DECLARE(bool) v34_get_primary_channel_active(v34_state_t *s);

/*! Get the current RX stage of the V.34 state machine.
    \param s The modem context.
    \return The current RX stage (v34_rx_stages_e value). */
SPAN_DECLARE(int) v34_get_rx_stage(v34_state_t *s);

/*! Level of the far end's 1800 Hz guard tone relative to its 2400 Hz carrier,
    in dB (V.34 10.1.2.1, 10.1.2.3).  About +1 dB while the peer holds Tone A,
    about -6 dB while it transmits an INFO sequence, so the ratio distinguishes
    the two states.  \param valid set to 0 when neither bin has usable signal.
*/
SPAN_DECLARE(float) v34_get_guard_carrier_db(v34_state_t *s, int *valid);

/*! Get the current RX symbol-rate code (v34_baud_rate_e, 0=2400..5=3429).
    After v34_v90_prepare_upstream_data() this is the negotiated V.90
    upstream data baud (3000 or 3200 per V.90 §6.2), not the CP
    control-channel rate.  Primarily a regression-test hook.
    \param s The modem context.
    \return The RX baud-rate code, or -1 on error. */
/*! Start a V.34 11.7 cleardown from data mode: S, S-bar, then MP requesting
    zero rates.  Returns 0 if started.  The responder is the ordinary 11.6
    responder; both end by v34_cleardown_complete() reading true. */
SPAN_DECLARE(int) v34_start_cleardown(v34_state_t *s);

/*! True once an 11.7 cleardown has completed (MP' received and sent): the
    caller should now terminate the connection. */
SPAN_DECLARE(bool) v34_cleardown_complete(v34_state_t *s);

/*! The peer's INFO0 CME bit (V.34 11.4/11.6 use a 30 s deadline when it is set). */
SPAN_DECLARE(bool) v34_get_far_cme(v34_state_t *s);

SPAN_DECLARE(int) v34_get_rx_baud_rate(v34_state_t *s);

/*! Whether the peer's INFO0 permits this symbol rate (in baud). */
SPAN_DECLARE(bool) v34_peer_supports_baud(const v34_state_t *s, int baud);

/*! Get the current RX carrier selection.
    \param s The modem context.
    \return Non-zero for the high carrier, zero for low, or -1 on error. */
SPAN_DECLARE(int) v34_get_rx_high_carrier(v34_state_t *s);

/* V.90 digital modem: arm (on != 0) or disarm the sample-domain detector for
   the analogue modem's 9.3.2.7 S while we transmit Jd.  It watches both
   carriers, because the RasFinder sends that S on the other carrier from its
   Phase 3 upstream. */
SPAN_DECLARE(void) v34_v90_arm_jd_s_watch(v34_state_t *s, int on);
/* True once if the last S event was found by the line watch (already spectrally verified). */
SPAN_DECLARE(bool) v34_v90_take_line_s_event(v34_state_t *s);

/*! Get the current TX symbol-rate code (v34_baud_rate_e, 0=2400..5=3429).
    \param s The modem context.
    \return The TX baud-rate code, or -1 on error. */
SPAN_DECLARE(int) v34_get_tx_baud_rate(v34_state_t *s);

/*! Get the current TX carrier selection.
    \param s The modem context.
    \return Non-zero for the high carrier, zero for low, or -1 on error. */
SPAN_DECLARE(int) v34_get_tx_high_carrier(v34_state_t *s);

/*! Get the Phase 2 round-trip delay estimate.
    \param s The modem context.
    \return The estimate in 8000 Hz sample times, or 0 if unavailable. */
SPAN_DECLARE(int) v34_get_round_trip_delay_samples(v34_state_t *s);
SPAN_DECLARE(int) v34_get_v90_rtded_samples(v34_state_t *s);

/*! Get the effective U_INFO selected for a locally transmitted V.90 INFO1a.
    This can be lower than the configured preference when INFO0d's maximum
    digital transmit power requires it.
    \param s The modem context.
    \return U_INFO (67..127), or 0 when not in the analogue V.90 role. */
SPAN_DECLARE(int) v34_get_v90_tx_u_info(v34_state_t *s);

/*! True only after a locally built Table 18 INFO1a selected PCM upstream. */
SPAN_DECLARE(bool) v34_v92_pcm_upstream_selected(v34_state_t *s);

/*! Get the current TX stage of the V.34 state machine.
    \param s The modem context.
    \return The current TX stage (v34_tx_stages_e value). */
SPAN_DECLARE(int) v34_get_tx_stage(v34_state_t *s);

/*! True when the duplex answerer has no compatible INFO1a selection. */
SPAN_DECLARE(bool) v34_phase2_no_rate_pair(v34_state_t *s);

/*! \brief The half-duplex primary channel data signalling rate settled by the
           V.34 12.4 MPh exchange, in bit/s, or 0 if no MPh has been received.
           12.4.1.3 and 12.4.2.4 are the same rule read from the two ends, so
           the source's transmit rate and the recipient's receive rate are the
           same number and both modems return it.
    \param s The modem context.
    \return The negotiated rate in bit/s, or 0. */
SPAN_DECLARE(int) v34_get_hdx_negotiated_bit_rate(v34_state_t *s);

/*! True after the clause 12 PPh/MPh/E exchange has entered control data. */
SPAN_DECLARE(bool) v34_get_hdx_control_channel_ready(v34_state_t *s);

/*! Get the U_INFO value from the received INFO1a (V.90 mode).
    \param s The modem context.
    \return The U_INFO Ucode (0-127), or 0 if not yet received. */
SPAN_DECLARE(int) v34_get_v90_u_info(v34_state_t *s);

/*! Get the most recently decoded analogue-side INFO0a fields in V.90 mode.
    \param s The modem context.
    \param info Output frame fields.
    \return 1 if a valid INFO0a has been received, otherwise 0. */
SPAN_DECLARE(int) v34_get_v90_received_info0a(v34_state_t *s, v34_v90_info0a_t *info);

/*! Get the most recently decoded analogue-side INFO1a fields in V.90 mode.
    \param s The modem context.
    \param info Output frame fields.
    \return 1 if a valid INFO1a has been received, otherwise 0. */
SPAN_DECLARE(int) v34_get_v90_received_info1a(v34_state_t *s, v34_v90_info1a_t *info);

/*! Get the most recently decoded digital-side INFO1d fields in V.90 mode.
    \param s The modem context.
    \param info Output frame fields.
    \return 1 if a valid INFO1d has been received, otherwise 0. */
SPAN_DECLARE(int) v34_get_v90_received_info1d(v34_state_t *s, v34_v90_info1d_t *info);

/*! Get the most recent V.34/V.90 RX event code.
    \param s The modem context.
    \return The current rx.received_event value (v34_events_e). */
SPAN_DECLARE(int) v34_get_rx_event(v34_state_t *s);

/*! Clear a reported V.90 peer-retrain event after the external digital-side
    state machine has consumed or rejected it.  Other RX events are left
    untouched.
    \param s The modem context. */
SPAN_DECLARE(void) v34_v90_clear_peer_retrain_event(v34_state_t *s);

/*! Answer a peer-initiated V.90 retrain per §9.5.1.2: 70 ± 5 ms of silence,
    then Tone B with the receiver conditioned for the Tone A phase reversal
    (§9.2.1.1.3).  Call after v34_restart()/v34_set_v90_mode() so the retrained
    Phase 2 skips the INFO0 exchange, which §9.5 omits.  No-op unless the
    context is a V.90 digital answerer.
    \param s The modem context. */
SPAN_DECLARE(void) v34_v90_start_retrain_response(v34_state_t *s);

/*! V.90 digital modem, a retrain told apart from V.92 modem-on-hold (V.92
    9.10.1.1, Cor.1 9.7.1.2 NOTE).  The application has been sending Tone B
    itself and has already seen the peer's first Tone A reversal, so the
    ordinary response -- silence, Tone B, wait for that reversal -- would wait
    for one that has gone by.  This arms Phase 2 with the reversal counted:
    the receiver detects Tone A for the second reversal, and the transmitter
    is parked while the application completes 11.2.1.1.3 (Tone B for 40 ms
    after the reversal, then 10 ms reversed) on its own carrier, so there is
    no phase step at the hand-over.  Call v34_v90_retrain_first_b_silence()
    the moment that reversed tone ends. */
SPAN_DECLARE(void) v34_v90_retrain_after_reversal(v34_state_t *s);

/*! See v34_v90_retrain_after_reversal(): enter 11.2.1.1.4's silence, from
    which the round trip is timed to the peer's second reversal. */
SPAN_DECLARE(void) v34_v90_retrain_first_b_silence(v34_state_t *s);

/*! \brief Start a V.34 11.5 retrain: 70 ms of silence, then this role's tone
           (Tone A for the answer modem, Tone B for the call modem), with the
           INFO0 exchange omitted.  Use INSTEAD of restarting into Phase 2 at
           INFO0, which puts a modulated carrier in front of a peer that is
           waiting for a tone.
    In half-duplex primary mode, run clause 12.7 with a fresh tone ranging
    and primary training exchange, preserving DS0 sample clocks. From an
    established half-duplex control channel, initiate the clause 12.8 AC
    exchange instead.
    \param s The V.34 context. */
SPAN_DECLARE(void) v34_start_retrain(v34_state_t *s);

/*! \brief Give a new context the INFO0 that the far modem sent before the
           context was made, for a v34_start_retrain(), which has no INFO0.
    \param s The V.34 context.
    \param bits Bits 12:28 of V.34's Table 14, bit 12 the least significant. */
SPAN_DECLARE(void) v34_set_far_info0(v34_state_t *s, uint32_t bits);

/*! Mark the retrain just started by v34_start_retrain() as OURS (11.5.1.1 /
    11.5.2.1) rather than a response to the peer's (11.5.1.2 / 11.5.2.2). */
SPAN_DECLARE(void) v34_retrain_initiated(v34_state_t *s);

/*! \brief Which arithmetic this library was compiled with.  Reported at
           startup so a live A/B of the two datapaths can confirm from the log
           which arm ran, and so a libspandsp built one way against an
           application built the other cannot pass unnoticed -- which is the
           failure mode a -D in CFLAGS invites.
    \return non-zero if built with V34_FIXED_POINT. */
SPAN_DECLARE(int) v34_datapath_is_fixed_point(void);

/*! \brief Has the plain V.34 data mode stopped decoding?  V.34 11.5/11.6
           give a receiver in that state a retrain and a rate renegotiation;
           this is what says it is in it.
    \param s The V.34 context.
    \return non-zero if the received symbols have been off the constellation
            for long enough to be a failure rather than a burst. */
/*! Get the receive SNR of the data mode in use: mean squared target point
    over mean squared distance from the grid, averaged over about 4096
    symbols and reset at each DATA entry.
    \param s The modem context.
    \param snr_db The SNR, when one is available.
    \param symbols If not NULL, the symbols counted since DATA entry.
    \return 0, or -1 before V34_DATA_SNR_MIN_SYMBOLS symbols of DATA. */
SPAN_DECLARE(int) v34_get_data_snr_db(v34_state_t *s, float *snr_db, int *symbols);

/*! The highest rate (bit/s) a data-mode SNR reading supports at the current
    receive symbol rate, from this receiver's calibration; 0 if none. */
SPAN_DECLARE(int) v34_rx_data_snr_rate(v34_state_t *s, float snr_db);

/*! The data-mode SNR (dB) a rate needs at the current receive symbol rate;
    99 if that rate is not calibrated. */
SPAN_DECLARE(float) v34_rx_data_snr_threshold_db(v34_state_t *s, int bps);

SPAN_DECLARE(int) v34_data_carrier_lost(v34_state_t *s);
/*! Minimum time in data mode for the receiver to declare sustained loss. */
SPAN_DECLARE(int) v34_data_loss_observation_ms(const v34_state_t *s);

/*! \brief Clear a reported peer retrain, role-independently.  The event is
           application-owned; left set it suppresses the ordinary handshake
           events for the rest of the call.
    \param s The V.34 context. */
SPAN_DECLARE(void) v34_clear_peer_retrain_event(v34_state_t *s);

/*! \brief Clear a reported peer rate renegotiation (V.90 9.6.2 / V.34 11.6)
           and re-arm the detector.
    \param s The V.34 context. */
SPAN_DECLARE(void) v34_clear_peer_reneg_s_event(v34_state_t *s);

/* V.90 9.6.1.2.1: true once the peer's S (reported as V34_EVENT_PEER_RENEG_S)
   has ended, i.e. the S-to-S-bar transition has gone by.  Durable until the
   next S report or receiver restart. */
SPAN_DECLARE(bool) v34_peer_reneg_s_ended(v34_state_t *s);

/*! \brief Start a V.34 11.6 rate renegotiation from data mode.  The spec
           offers this as the way to "resynchronize the receiver without going
           through a complete retrain": it re-runs Phase 4's S, S-bar, TRN, MP,
           MP', E and B1 without returning to Phase 2.  Both roles run the same
           sequence; 11.6.1.1 and 11.6.1.2 differ only in who sends S first,
           and a responder calls this having already detected the initiator's.
    \param s The V.34 context.
    \return 0 on success, -1 if the context is not in data mode. */
SPAN_DECLARE(int) v34_start_rate_renegotiation(v34_state_t *s);

/*! V.34 11.6.1.2: answer a rate renegotiation the peer has opened (its S
    already detected).  Same transmit sequence as the initiator's. */
SPAN_DECLARE(int) v34_answer_rate_renegotiation(v34_state_t *s);

/*! \brief Is a V.34 11.6 rate renegotiation in progress?
    \param s The V.34 context.
    \return non-zero while one is running. */
SPAN_DECLARE(int) v34_rate_renegotiation_active(v34_state_t *s);

/*! Milliseconds of data the transmitter has sent since its B1 ended (0 when
    not transmitting data). */
SPAN_DECLARE(int) v34_get_tx_data_ms(v34_state_t *s);

/*! \brief Note that a recovery has been started for the current loss, so the
           same one does not start another.
    \param s The V.34 context. */
SPAN_DECLARE(void) v34_clear_data_carrier_lost(v34_state_t *s);

/*! Start the analogue-modem side of V.90 §9.5.2 after v34_restart(): 70 ± 5 ms
    silence, Tone A, Tone B detection/reversals, then §9.2.2.1.4.  This is used
    for both initiating (§9.5.2.1) and responding (§9.5.2.2), since the latter
    has already observed the required 50 ms of Tone B.
    \param s The V.90 analogue/calling modem context. */
SPAN_DECLARE(void) v34_v90_start_analogue_retrain(v34_state_t *s);

/*! Get the number of distinct, strictly detected Phase 3 S transitions.
    \param s The modem context.
    \return A monotonically increasing count for the current training attempt. */
SPAN_DECLARE(int) v34_get_phase3_s_event_count(v34_state_t *s);

/* True while the Phase 3 S detector has confirmed the alternating-point
   structure of V.34 10.1.3.7, rather than only a dominant rotation. */
SPAN_DECLARE(bool) v34_phase3_s_alternation_confirmed(v34_state_t *s);

/* Keep the V.34 upstream receiver in the V.90 Phase 3 S-detection path after
   the digital-side application has consumed analogue Ja.  The V.90 digital
   transmitter is external to SpanDSP, so the ordinary V.34 transmitter must
   not consume Ja by advancing both halves of the modem into Phase 4. */
SPAN_DECLARE(void) v34_v90_arm_phase3_s_detector(v34_state_t *s);

/*! Tell the receiver whether the analogue modem is currently required to be
    silent (true while we transmit Jd, per V.90 §9.3.2.4/§9.3.2.7; false during
    DIL, where §9.3.2.9 permits SCR).  While set, sustained energy that does not
    resolve into S is reported as a peer retrain.
    \param s The V.34 context.
    \param expect Non-zero while the far end must be silent. */
SPAN_DECLARE(void) v34_v90_set_phase3_expect_silence(v34_state_t *s, int expect);

/*! Copy one continuously decoded Phase 3 Ja hypothesis as unpacked bits. */
SPAN_DECLARE(int) v34_v90_copy_phase3_ja_bits(v34_state_t *s,
                                               int hypothesis,
                                               uint8_t bits[],
                                               int max_bits);

/*! Copy one Phase 3 Ja hypothesis before descrambling, as unpacked bits. */
SPAN_DECLARE(int) v34_v90_phase3_ja_total_bits(v34_state_t *s, int hypothesis);
SPAN_DECLARE(int) v34_v90_copy_phase3_ja_bits_from(v34_state_t *s, int hypothesis, int from,
                                                   uint8_t bits[], int max_bits, int *first_abs);

SPAN_DECLARE(int) v34_v90_copy_phase3_ja_raw_bits(v34_state_t *s,
                                                   int hypothesis,
                                                   uint8_t bits[],
                                                   int max_bits);

/*! Get the number of Phase 3 J-detector bits accumulated so far.
    \param s The modem context.
    \return The current rx.phase3_j_bits counter. */
SPAN_DECLARE(int) v34_get_phase3_j_bits(v34_state_t *s);

/*! Get the current Phase 3 far-end J TRN mode hint.
    \param s The modem context.
    \return -1 if unknown, 0 for 4-point, 1 for 16-point. */
SPAN_DECLARE(int) v34_get_phase3_j_trn16(v34_state_t *s);

/*! Get the current Phase 3 TRN lock score hint.
    \param s The modem context.
    \return The current rx.phase3_trn_lock_score percentage, or -1 if unknown. */
SPAN_DECLARE(int) v34_get_phase3_trn_lock_score(v34_state_t *s);

/*! Get whether the transmitter has switched into data mode.
    \param s The modem context.
    \return Non-zero once tx_data_mode is active. */
SPAN_DECLARE(int) v34_get_tx_data_mode(v34_state_t *s);

/*! Override the per-direction MP signalling-rate advertisement used during
    Phase 4. Rates use the V.34 MP N coding, where rate = N * 2400 bps and
    N must be between 1 and 14 inclusive.
    \param s The modem context.
    \param bit_rate_a_to_c Maximum answerer-to-caller signalling rate N.
    \param bit_rate_c_to_a Maximum caller-to-answerer signalling rate N. */
SPAN_DECLARE(void) v34_set_mp_rate_policy(v34_state_t *s, int bit_rate_a_to_c, int bit_rate_c_to_a);

/*! V.34 11.6 fall-forward: the N our receive direction asks for in the next
    MP, measured in data mode.  It replaces the INFO1 projection and the
    Phase-4 TRN measurement for that direction; the rate policy and +MS still
    cap it.  0 clears it.
    \param s The modem context.
    \param n The signalling rate N (1-14), or 0. */
SPAN_DECLARE(void) v34_set_mp_rx_data_rate(v34_state_t *s, int n);

/*! Read the signalling rates settled by the last Phase 4 MP exchange, in the
    V.34 MP N coding (rate = N * 2400 bps).
    \param s The modem context.
    \param bit_rate_a_to_c Filled with the answerer-to-caller N.
    \param bit_rate_c_to_a Filled with the caller-to-answerer N.
    \return 0 if a negotiated pair is available, -1 otherwise. */
SPAN_DECLARE(int) v34_get_negotiated_mp_rates(v34_state_t *s,
                                              int *bit_rate_a_to_c,
                                              int *bit_rate_c_to_a);

/*! Get the rates MP settled on as seen from this end, in bits per second.  A V.90 call that
    fell back to V.34 has the call and answer roles swapped, which this accounts for.
    \return 0 for OK, or -1 if no rates have been negotiated. */
SPAN_DECLARE(int) v34_get_negotiated_directional_rates(v34_state_t *s,
                                                       int *tx_bit_rate,
                                                       int *rx_bit_rate);

/*! The highest rates the peer's last MP permits (V.34 11.4.1.1.4/.2.4), as
    the MP N coding: what a renegotiation could reach if this modem offered
    everything.  \return 0 if an MP has been received, -1 otherwise. */
SPAN_DECLARE(int) v34_get_peer_mp_ceiling(v34_state_t *s,
                                          int *bit_rate_a_to_c,
                                          int *bit_rate_c_to_a);

/*! Bound the data signalling rates this modem's MP offers, as V.250 6.4.1's
    +MS asks: per direction (this modem's transmit and receive), in bit/s,
    0 meaning no bound.  The maxima cap the MP rate fields; the minima clear
    the slower rates from the MP rate mask, which both directions share
    (Table 20 bits 35:49), so the floor there is the lower of the two minima
    and a direction-specific minimum above it is the caller's to enforce.
    Survives v34_restart(); v34_init() clears it. */
SPAN_DECLARE(void) v34_set_mp_rate_limits(v34_state_t *s, int min_tx, int max_tx,
                                          int min_rx, int max_rx);

/*! Clear any explicit MP signalling-rate override so Phase 4 falls back to the
    modem's locally-derived defaults.
    \param s The modem context. */
SPAN_DECLARE(void) v34_clear_mp_rate_policy(v34_state_t *s);

/*! Resolve two V.34 MP rate offers according to 11.4.1.1.4/.2.4 and
    Table 20 bit 50.
    \return 0 on success, or -1 when no mutually enabled rate exists. */
SPAN_DECLARE(int) v34_negotiate_mp_rates(const v34_mp_rate_offer_t *local,
                                         const v34_mp_rate_offer_t *remote,
                                         int *rate_a_to_c,
                                         int *rate_c_to_a);

/*! Force the transmitter/receiver pair into Phase 4 startup. Intended for
    external V.90 downstream implementations which handle Phase 3 themselves
    and then hand control back to SpanDSP for native V.34/V.90 Phase 4. */
SPAN_DECLARE(void) v34_force_phase4(v34_state_t *s);

/*! Start immediate V.90 CPt acquisition on the primary-channel receiver.
    This is the digital-answerer companion to v34_force_phase4() when an
    external V.90 implementation owns Ri and the project-owned CP framer owns
    the variable-length Table 14 message. The receiver enters its dedicated
    V90_CP stage; ordinary V.34 MP frame lengths, timeouts and E handling do
    not run there. */
SPAN_DECLARE(void) v34_force_v90_phase4_cp_rx(v34_state_t *s);

/* V.90 9.6.1.1.1 renegotiation receive conditioning: S, S-bar, then CP. */
SPAN_DECLARE(void) v34_v90_condition_rx_for_reneg_s(v34_state_t *s);

/* V.90 9.6.1.1.1: watch for the analogue modem's S answer to our own Rd. */
SPAN_DECLARE(void) v34_v90_watch_reneg_s(v34_state_t *s, int on);

/* V.90 9.6.1.1.1 CP conditioning for a rate renegotiation (fresh equalizer). */
SPAN_DECLARE(void) v34_v90_force_reneg_cp_rx(v34_state_t *s);

/*! Force the primary-channel receiver into Phase 3 PP/TRN conditioning.
    Intended for offline V.90 replay after INFO1 has already been decoded;
    the trained equalizer is preserved by a later v34_force_phase4(). */
/* x2 Draft 0.33 3.4: marker-selected V.34 upstream without INFO1.
 * Returns -1 for unsupported indices; does not transmit a V.90 handshake. */
SPAN_DECLARE(int) v34_x2_prepare_upstream(v34_state_t *s, int baud_index, int high_carrier);
SPAN_DECLARE(void) v34_force_phase3_rx(v34_state_t *s);

/*! Seed the receive-side Phase 4 MP parameters when an external/offline
    detector has already validated the answer modem's MP frame.  The rate is
    the V.34 MP N value (rate = N * 2400 bit/s), and precoder_coeffs contains
    h(1..3) as interleaved Q2.14 real/imaginary values.  Passing NULL selects
    zero coefficients (MP0).
    \return 0 on success, or -1 for invalid parameters. */
SPAN_DECLARE(int) v34_seed_rx_mp(v34_state_t *s,
                                 int bit_rate_n,
                                 int trellis_size,
                                 int use_non_linear_encoder,
                                 int expanded_shaping,
                                 const int16_t precoder_coeffs[6]);

/*! Seed a transmit data mapper at the reset state used for B1.  This is the
    transmit-side counterpart of v34_seed_rx_mp() and is primarily useful to
    build deterministic B1 reference mapping frames for offline acquisition. */
SPAN_DECLARE(int) v34_seed_tx_data(v34_state_t *s,
                                   int bit_rate_n,
                                   int trellis_size,
                                   int use_non_linear_encoder,
                                   int expanded_shaping,
                                   const int16_t precoder_coeffs[6]);

/*! Hand an externally sequenced V.90 analogue transmitter from E to B1/data.
    Seeds the V.34 data mapper from the validated V.90 MP, emits B1 as the
    first all-ones data frame (V.90 §8.5.1/§9.4.2.5), then takes bits from the
    modem's normal get-bit callback.  The existing carrier/modulator phase is
    preserved across the handover.
    \return 0 on success, or -1 for invalid modulation parameters. */
SPAN_DECLARE(int) v34_v90_begin_tx_data(v34_state_t *s,
                                        int bit_rate_n,
                                        int trellis_size,
                                        int use_non_linear_encoder,
                                        int expanded_shaping,
                                        const int16_t precoder_coeffs[6]);

/*! Arm v34_v90_begin_tx_data() to run on the symbol after the external
    symbol source reports, through done_fn, that it has finished.  V.90
    §9.4.2.5 puts B1 straight after E; a handover at the next v34_tx() call
    instead filled the rest of that block with silence and shifted every data
    frame the digital modem received.
    \return 0 on success, or -1 if no external source is running. */
SPAN_DECLARE(int) v34_v90_arm_tx_data(v34_state_t *s,
                                      int bit_rate_n,
                                      int trellis_size,
                                      int use_non_linear_encoder,
                                      int expanded_shaping,
                                      const int16_t precoder_coeffs[6],
                                      bool (*done_fn)(void *user_data));

/*! Zero-based scrambler tap for v34_v90_begin_tx_data() and
    v34_v90_arm_tx_data(): 0 (default) for V.90's GPA, 17 for GPC. */
SPAN_DECLARE(void) v34_tx_set_data_scrambler_tap(v34_state_t *s, int tap);

/*! Diagnostic: symbols the data encoder runs ahead (generated and discarded)
    when v34_v90_arm_tx_data() hands over. */
SPAN_DECLARE(void) v34_tx_set_data_advance(v34_state_t *s, int symbols);

/*! INFO0 bits 21:23 we send and apply (V.34 Table 12): maximum symbol-rate
    difference in steps, 0..5; anything else restores the capability value.
    V34_INFO0_MAX_BAUD_DIFF, when set, still wins. */
SPAN_DECLARE(void) v34_set_info0_max_baud_difference(v34_state_t *s, int steps);

/*! INFO1c bits 40:49 (V.34 Table 15): send `code` as the frequency offset
    instead of the measured one when `set`.  V34_INFO1C_FO still wins. */
SPAN_DECLARE(void) v34_set_info1c_frequency_offset(v34_state_t *s, bool set, int code);

/*! The received INFO1a's projected maximum rate for our transmit direction
    (V.34 Table 16 bits 30:33), as N; -1 before an INFO1a. */
SPAN_DECLARE(int) v34_get_info1a_projected_n(v34_state_t *s);

/*! Produce one complete V.34 mapping frame (eight Q9.7 complex symbols). */
SPAN_DECLARE(int) v34_get_mapping_frame_state(v34_state_t *s,
                                              int16_t bits[16]);

/*! Set the final complex transform between the trained primary-channel
    equalizer and the V.34 data constellation slicer.  Rotation is 0..3 in
    counter-clockwise quarter turns. */
SPAN_DECLARE(int) v34_set_rx_data_transform(v34_state_t *s,
                                            float scale,
                                            int rotation,
                                            int conjugate);

/*! Enter receive DATA mode after externally validated E/B1 timing. */
SPAN_DECLARE(int) v34_begin_rx_data(v34_state_t *s);
/* V.90 9.4.2.4-.5: search the buffered upstream B1 after a CRC-valid CP',
   without claiming reception of E. Complete B1 validation still gates bits. */
SPAN_DECLARE(int) v34_v90_begin_b1_search(v34_state_t *s);
/*! Start the B1 search at E for a caller that decoded a CRC-valid MP' from
    the audio itself (V.34 11.4.1.1.4: E and B1 follow MP').  Unlike
    v34_v90_begin_b1_search() the anchor is not moved back and the 4-point
    MP'/E fallback stays available.
    \return 0 on success, or -1 if the upstream is not prepared. */
SPAN_DECLARE(int) v34_begin_b1_search_after_mp_ack(v34_state_t *s);

/*! Configure the receive data parameters (rate/trellis/parms) for the V.90
    answerer's upstream V.34 data channel WITHOUT touching the Phase 4
    stage, hypothesis lock or scrambler state.  Unlike v34_seed_rx_mp(),
    this is safe to call while the live CP bit tap is still running: the
    engine detects the analogue modem's E itself and then calls
    v34_begin_rx_data().  baud_rate is the negotiated V.34 symbol-rate code;
    V.90 §6.2 requires digital-modem support for codes 3 (3000) and 4 (3200).
    high_carrier is the corresponding INFO1d row's carrier selection. bit_rate
    is in bps and must be legal for that symbol rate. */
SPAN_DECLARE(int) v34_v90_prepare_upstream_data(v34_state_t *s,
                                                int baud_rate,
                                                int high_carrier,
                                                int bit_rate,
                                                int trellis_size);

/* External PCM protocols may select V.34 clause 7 GPC (18/23) rather
 * than V.90 6.5's GPA (5/23). Set before preparing B1/data; tap is 5 or 18.
 * This affects only the local receiver, never the transmitted scrambler. */
SPAN_DECLARE(int) v34_set_rx_data_scrambler(v34_state_t *s, int tap);

/*! Report whether the V.90 upstream receiver has acquired its T/3
    timing/equalizer solution from the known B1 frame (9 kHz at 3000 baud,
    9.6 kHz at 3200 baud). */
SPAN_DECLARE(int) v34_v90_upstream_rx_acquired(v34_state_t *s);

/*! Start capturing the V.90 upstream on the T/3 branch at Phase 4, before the
    data parameters are known (capture only; v34_v90_prepare_upstream_data()
    later keeps the ring). */
SPAN_DECLARE(int) v34_v90_upstream_capture_early(v34_state_t *s);

/*! SNR (dB) of the newest symbols captured on the T/3 branch, measured as a
    4-point signal; 0 if not available. */
SPAN_DECLARE(float) v34_v90_upstream_4point_snr(v34_state_t *s, int symbols);
/* Drop the T/3 upstream lock so the next v34_v90_prepare_upstream_data()
   restarts capture and v34_begin_rx_data() acquires a fresh B1: an x2
   in-data rate change ends in E and B1 at the newly selected rate. */
SPAN_DECLARE(void) v34_v90_upstream_rearm(v34_state_t *s);
/* Fast decision-error estimate of the V.90/x2 T/3 upstream and the operating
   point it settled at after B1 (0 until settled).  A caller that delivers
   bits without error control uses them to stop passing noise upward. */
SPAN_DECLARE(float) v34_v90_upstream_rx_error(v34_state_t *s, float *settled);

/*! Has the V.90 upstream lost carrier -- the symbols at the white level for
    long enough that only a re-acquisition will bring them back?  V.90 9.6
    rate renegotiation is that re-acquisition: it ends in a fresh B1, which is
    what this receiver acquires against.
    \param s The V.34 context.
    \return non-zero if the upstream has lost carrier. */
SPAN_DECLARE(int) v34_v90_upstream_carrier_lost(v34_state_t *s);
SPAN_DECLARE(int) v34_v90_upstream_acq_abandoned(v34_state_t *s);

/*! Note that recovery has been started for the current loss, so it is not
    started twice.
    \param s The V.34 context. */
SPAN_DECLARE(void) v34_v90_upstream_clear_carrier_lost(v34_state_t *s);

/*! Has an established V.90 upstream receiver suffered an abrupt
    discontinuity which its bounded local timing search cannot repair?
    V.90 9.6 and V.34 11.6 require the actual receiver resynchronization to
    use the training exchange ending in E/B1, with a new superframe.
    This event is intentionally earlier and narrower than carrier_lost.
    \param s The V.34 context.
    \return non-zero if the engine should request protocol resynchronization. */
SPAN_DECLARE(int) v34_v90_upstream_resync_required(v34_state_t *s);

/*! Clear a reported abrupt-discontinuity resynchronization request after the
    engine has accepted it.
    \param s The V.34 context. */
SPAN_DECLARE(void) v34_v90_upstream_clear_resync_required(v34_state_t *s);

/*! Read internal V.90 upstream resampler accounting.  Both counts are DSP-side
    diagnostics; the external bearer remains an 8 kHz stream. */
SPAN_DECLARE(void) v34_v90_upstream_sample_counts(v34_state_t *s,
                                                  int64_t *input_8k,
                                                  int64_t *output_t3);

/*! Set U_INFO for a V.90 analogue-role INFO1a — Table 11 bits 25:31, the Ucode
    the digital modem uses for Sd and TRN1d (§8.4.4, §8.4.5).  The analogue
    modem chooses it, so its receiver must be told the same value.  Call before
    Phase 2.  0 restores the default.
    \param s The modem context.
    \param u_info Ucode, 0 to 127. */
SPAN_DECLARE(void) v34_set_v90_u_info(v34_state_t *s, int u_info);

/*! An external per-baud symbol source for the V.34 modulator.  The symbol is
    returned in normalised units: 1.0 is one constellation step, so the 4-point
    training constellation is (±0.7071068, ±0.7071068).  Nominal symbol RMS,
    pulse shaping, carrier and gain are applied by the modulator. */
typedef void (*v34_tx_external_symbol_func_t)(void *user_data, float *re, float *im);

/*! Drive the V.34 modulator from an external symbol source, bypassing the
    Phase 2/3/4 transmit state machine entirely.

    This exists for the V.90 analogue role.  The analogue modem's Phase 3
    signals (S, S̄, PP, TRN, Ja, SCR) are V.34-modulated, but their sequencing
    is governed by events in the *PCM* downstream — the Sd-to-S̄d transition,
    Jd, J'd, DIL (§9.3.2) — which this module never sees, because that
    direction is not V.34 at all.  So only the modulator is reused here; the
    state machine stays with the caller, and the receiver is untouched.

    \param s The modem context.
    \param baud_rate Symbol rate as a code from 0 (2400) to 5 (3429).
    \param high_carrier True to use the higher of the two carrier options.
    \param fn Symbol source, called once per baud.
    \param user_data Opaque pointer passed to fn.
    \return 0 on success, -1 on a bad baud rate or a NULL source. */
SPAN_DECLARE(int) v34_tx_start_external_symbols(v34_state_t *s,
                                                int baud_rate,
                                                int high_carrier,
                                                v34_tx_external_symbol_func_t fn,
                                                void *user_data);

/*! Replace the active data mapper with an external symbol source without
    resetting carrier phase, baud timing, or pulse-shaper history.  Used at
    V.90 §9.6's data-frame-aligned rate-renegotiation seam. */
SPAN_DECLARE(int) v34_v90_resume_external_symbols(v34_state_t *s,
                                                  v34_tx_external_symbol_func_t fn,
                                                  void *user_data);

/*! Stop an external symbol source and leave the transmitter silent.
    \param s The modem context. */
SPAN_DECLARE(void) v34_tx_stop_external_symbols(v34_state_t *s);

/*! Decode one complete V.34 mapping frame (eight Q9.7 complex symbols). */
SPAN_DECLARE(void) v34_put_mapping_frame_state(v34_state_t *s,
                                               int16_t bits[16]);

/*! Enable V.90 mode on a V.34 modem context.  When enabled, the digital
    modem sends INFO0d (V.90 Table 7) instead of standard V.34 INFO0 during
    Phase 2, and expects INFO0a (V.90 Table 8) from the analog modem.
    Must be called after v34_init() and before training begins.
    \param s The modem context.
    \param pcm_law PCM coding: 0 = µ-law, 1 = A-law. */
SPAN_DECLARE(void) v34_set_v90_mode(v34_state_t *s, int pcm_law);

/*! Hold the first INFO0 back by ms of silence; call straight after
    v34_set_v90_mode() when the caller has not itself kept V.8's 75 ms. */
SPAN_DECLARE(void) v34_tx_hold_first_info0(v34_state_t *s, int ms);

/*! Experimental K56flex common Phase 2 (Draft 0.23 4.1; V.34 11.2.1.2.5).
    Align the shaped CC reversal with the unshaped L1 probe on transmit.
    Does not alter RX measurement, manufacture INFO1, or enter DATA. */
SPAN_DECLARE(void) v34_set_k56_phase2(v34_state_t *s, int enabled);

/*! K56flex upstream receive: watch for the V.34 retrain tone of the peer's
    own role (call modem Tone B, answer modem Tone A), not V.90's swapped one. */
SPAN_DECLARE(void) v34_set_k56_retrain_roles(v34_state_t *s, int enabled);

/*! Re-supply the peer's INFO0 bits 26:27 (V.92 Table 16 capability and
    short-Phase-2 request) after v34_restart() when the following Phase 2
    omits INFO0, as a V.90 9.5 retrain does.  V.92 9.3 makes the capability
    exchanged at startup govern every subsequent retrain; v34_restart()
    clears it, and without it INFO1d is built in the V.90 form with no
    PCM-upstream bit. */
SPAN_DECLARE(void) v34_set_v90_peer_info0_flags(v34_state_t *s, int raw_26_27);

/*! Configure V.92 INFO0 capability/request bits for either role.
    Table 15 INFO0d assigns short request to bit 26 and capability to bit 27;
    Table 16 INFO0a reverses those meanings. Peer capability must still be
    confirmed before selecting V.92; short Phase 2 requires both requests. */
SPAN_DECLARE(void) v34_set_v92_info0_capabilities(v34_state_t *s,
                                                   int v92_capable,
                                                   int short_phase2_requested);

/*! Enable PCM upstream: digital role advertises Table 17 INFO1d bit 70;
    analogue role selects Table 18 INFO1a only after receiving that offer.
    The caller must install a V.92 PCM startup/data controller at the Phase-2
    seam. Defaults to off.
    A digital peer advertising no PCM upstream support requires V.90 fallback
    even when both INFO0 capability bits agree. */
SPAN_DECLARE(void) v34_set_v92_pcm_upstream_capability(v34_state_t *s,
                                                        int pcm_upstream_capable);

/*! V.90 6.2's optional 3429-symbol/s upstream.  Digital role: set INFO0d
    bit 40 (Table 7) and offer INFO1d's 3429 row.  Analogue role: select 3429
    in INFO1a (Table 10 bits 34:36 = 5) when INFO0d bit 40 and INFO1d's row
    both allow it.  Defaults to off; v34_restart() clears it. */
/*! V.90 §9.2.2.1.9, analogue role: when enabled, the next INFO1a chooses V.34
    (Table 11) and this modem then runs V.34 Phase 3/4 as the answer modem. */
SPAN_DECLARE(void) v34_set_v90_analogue_v34(v34_state_t *s, int enable);
/*! True once a Table 11 INFO1a has gone out and the V.34 answer role is live. */
SPAN_DECLARE(bool) v34_v90_analogue_v34_selected(v34_state_t *s);
SPAN_DECLARE(void) v34_set_v90_upstream_3429(v34_state_t *s, int enable);

#if defined(__cplusplus)
}
#endif

#endif
/*- End of file ------------------------------------------------------------*/
