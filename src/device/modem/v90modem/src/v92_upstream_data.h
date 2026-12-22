/*
 * v92_upstream_data.h — V.92 PCM-upstream data-frame core
 *
 * Implements the analogue-modem data transmitter and deterministic receiver:
 * GPA (§6.3), the twelve-interval modulus encoder (§6.4.1), precoder and
 * prefilter (§6.4.2), inverse map (§6.4.3), and the initial 16-state V.34
 * convolutional-code/Viterbi path (§6.4.4).
 */

#ifndef V92_UPSTREAM_DATA_H
#define V92_UPSTREAM_DATA_H

#include <stdbool.h>
#include <stdint.h>

#include "v92_phase4_decode.h"

#ifdef __cplusplus
extern "C" {
#endif

#define V92_UPSTREAM_INTERVALS 12
#define V92_UPSTREAM_MAX_FRAME_BITS 72

typedef struct {
    uint8_t drn;                       /* Table 30: 1..19 during data mode */
    uint8_t moduli[V92_UPSTREAM_INTERVALS];
} v92_upstream_profile_t;

typedef struct {
    uint32_t scramble_reg;
    int previous_differential_sign;    /* d(f-1), initialized to zero */
} v92_upstream_tx_state_t;

typedef struct {
    uint32_t descramble_reg;
    int previous_differential_sign;    /* d(f-1), initialized to zero */
} v92_upstream_rx_state_t;

/* Which member of E(Ki) the precoder sends.  6.4.2 defines the classes
 * and leaves the choice to the transmitter; ours minimises |x(n)|.  The
 * others exist so a receiver can be tested against a peer that chooses
 * differently.  Set after v92_upstream_wave_tx_init(), which zeroes it. */
#define V92_UPSTREAM_MEMBER_MIN_X        0
#define V92_UPSTREAM_MEMBER_MOST_NEGATIVE 1
#define V92_UPSTREAM_MEMBER_MOST_POSITIVE 2
/* slmodemd's V92Precoder::process, from its disassembly: minimum x^2, but
 * the z range is computed with C truncation and, for k = 3, without the
 * parity bit, so when 2Ki + parity >= LC it admits eta >= LC, reads past
 * the constellation (zero) and sends 0 -- not a point.  For testing CPd
 * profiles against that peer. */
#define V92_UPSTREAM_MEMBER_SLMODEMD     3

/* Peer deviations from 6.4.2, for testing our receiver against them; set
 * after v92_upstream_wave_tx_init(), which zeroes them.  Both are an ESS
 * ES56H-PI as D-Modem's interop notes describe it (d-modem.github.io/
 * D-Modem/interop-details/), in CPd point units, where its grid step is 16:
 * FB_FLOOR: the precoder feedback is rounded down to the grid,
 *   x(n) = u(n) + 16 floor(fb/16) in place of u(n) + fb.
 * NEG_STEP: with no precoder coefficients, a negative point is sent one
 *   grid step farther out, u(n) - 16. */
#define V92_UPSTREAM_QUIRK_FB_FLOOR      1
#define V92_UPSTREAM_QUIRK_NEG_STEP      2

typedef struct {
    v92_upstream_tx_state_t data;
    uint8_t convolutional_state;
    double u_history[V92_CPD_MAX_TAPS];
    double x_history[V92_CPD_MAX_TAPS];
    double v_history[V92_CPD_MAX_TAPS];
    int class_member;                  /* V92_UPSTREAM_MEMBER_* */
    int quirks;                        /* V92_UPSTREAM_QUIRK_*, test only */
} v92_upstream_wave_tx_t;

typedef struct {
    v92_upstream_rx_state_t data;
    uint8_t convolutional_state;
    double u_history[V92_CPD_MAX_TAPS];
    double x_history[V92_CPD_MAX_TAPS];
    double v_history[V92_CPD_MAX_TAPS];
    uint64_t symbols;
    uint64_t slicing_errors;
    /* Next Viterbi frame starts from any trellis state (joining a stream
     * part way through, e.g. B1u after its first frame); cleared by the
     * decode, which leaves the survivor's end state. */
    bool any_initial_state;
    /* The last decoded frame's symbols as the decoder settled them: the
     * Viterbi survivor's signed constellation points (before the CPd gain G).
     * With no precoder or prefilter coefficients, G times these is what was
     * transmitted. */
    double decided[V92_UPSTREAM_INTERVALS];
} v92_upstream_wave_rx_t;

/* V.92 Table 30 and §6.1: rate=(drn+17)*8000/6, hence a twelve-symbol
 * data frame carries K=2*(drn+17) bits.  Zero is the cleardown code. */
int v92_upstream_bits_per_frame(uint8_t drn);

/* Validate the §6.4.1 requirement product(Mi) >= 2^K. */
bool v92_upstream_profile_validate(const v92_upstream_profile_t *profile);

void v92_upstream_tx_init(v92_upstream_tx_state_t *state);
void v92_upstream_rx_init(v92_upstream_rx_state_t *state);

/* Apply §6.3 GPA scrambling and §6.4.1 modulus encoding.  Bits are one per
 * byte in transmission order (b0 first); ki_out contains K0..K11. */
bool v92_upstream_encode_frame(v92_upstream_tx_state_t *state,
                               const v92_upstream_profile_t *profile,
                               const uint8_t *bits,
                               int bit_count,
                               uint8_t ki_out[V92_UPSTREAM_INTERVALS]);

/* Inverse of v92_upstream_encode_frame.  The Ki values are what the later
 * constellation/trellis receiver recovers. */
bool v92_upstream_decode_frame(v92_upstream_rx_state_t *state,
                               const v92_upstream_profile_t *profile,
                               const uint8_t ki[V92_UPSTREAM_INTERVALS],
                               uint8_t *bits_out,
                               int bits_max);

/* Reference §6.4.2-.4 waveform path.  It currently implements the 16-state
 * convolutional encoder selected by CPd trellis code 0.  Samples are linear
 * values after the CPd gain G; the live G.711 slicer/equalizer sits outside
 * this deterministic core. */
void v92_upstream_wave_tx_init(v92_upstream_wave_tx_t *state);
void v92_upstream_wave_rx_init(v92_upstream_wave_rx_t *state);
bool v92_upstream_wave_profile_validate(const v92_cpd_frame_t *cpd);
bool v92_upstream_wave_tx_profile_validate(const v92_cpd_frame_t *cpd);
bool v92_upstream_wave_encode_frame(v92_upstream_wave_tx_t *state,
                                    const v92_cpd_frame_t *cpd,
                                    const uint8_t *bits,
                                    int bit_count,
                                    double samples[V92_UPSTREAM_INTERVALS]);
bool v92_upstream_wave_decode_frame(v92_upstream_wave_rx_t *state,
                                    const v92_cpd_frame_t *cpd,
                                    const double samples[V92_UPSTREAM_INTERVALS],
                                    uint8_t *bits_out,
                                    int bits_max);

/* The waveform path from the modulus encoder's outputs Ki (K0..K11) on, and
 * its inverse: what the data frames above use after §6.4.1, and what RM and
 * RM' (8.7.4) use directly. */
bool v92_upstream_wave_encode_ki(v92_upstream_wave_tx_t *state,
                                 const v92_cpd_frame_t *cpd,
                                 const uint8_t ki[V92_UPSTREAM_INTERVALS],
                                 double samples[V92_UPSTREAM_INTERVALS]);
bool v92_upstream_wave_decode_ki(v92_upstream_wave_rx_t *state,
                                 const v92_cpd_frame_t *cpd,
                                 const double samples[V92_UPSTREAM_INTERVALS],
                                 uint8_t ki[V92_UPSTREAM_INTERVALS]);

/* 8.7.4: RM and RM' are fixed 12-symbol Ki patterns over the data-mode
 * moduli (Tables 25 and 26), sent through the data-mode precoder, prefilter
 * and trellis.  The analogue modem opens a fast parameter exchange with
 * 384T of RM and 24T of RM'; the classifier names a recovered frame. */
typedef enum { V92_RM_NONE, V92_RM, V92_RM_PRIME } v92_rm_class_t;
bool v92_upstream_rm_ki(const v92_cpd_frame_t *cpd, bool primed,
                        uint8_t ki[V92_UPSTREAM_INTERVALS]);
v92_rm_class_t v92_upstream_rm_classify(const v92_cpd_frame_t *cpd,
                                        const uint8_t ki[V92_UPSTREAM_INTERVALS]);

/* Three-transition, 16-state Viterbi decoder.  It keeps the two nearest
 * points per symbol and uses §6.4.4's Y0 parity/trellis constraint to correct
 * hard-slicer errors.  With precoder coefficients (any CPd for which
 * v92_upstream_viterbi_supported() holds) it first removes the §6.4.2
 * feedback from the observed samples: with LZ1 = 0 and LP2 = 0 the feedback
 * and the prefilter's feed-forward taps depend only on past x(n), which the
 * receiver has observed, so u(n) is known before any decision. */
bool v92_upstream_viterbi_supported(const v92_cpd_frame_t *cpd);
bool v92_upstream_wave_decode_viterbi_frame(
    v92_upstream_wave_rx_t *state,
    const v92_cpd_frame_t *cpd,
    const double samples[V92_UPSTREAM_INTERVALS],
    uint8_t *bits_out,
    int bits_max);

/* Continuous §6.4.4 trellis for already-equalised, unfiltered u(n).
 * Keep all 16 metrics across frame boundaries; emit one source frame after
 * four frames (48 symbols, 6 ms) of lookahead. This is decoder latency, not
 * a change to the bearer/sample clock. B1u acquisition still uses the short
 * frame decoder above, then seeds this receiver with its known end state. */
#define V92_UPSTREAM_TRELLIS_DELAY_FRAMES 4
#define V92_UPSTREAM_TRELLIS_DELAY_SYMBOLS \
    (V92_UPSTREAM_TRELLIS_DELAY_FRAMES*V92_UPSTREAM_INTERVALS)
#define V92_UPSTREAM_TRELLIS_HISTORY \
    (3*(V92_UPSTREAM_TRELLIS_DELAY_FRAMES + 1))

typedef struct {
    uint8_t previous;
    int16_t eta[4];
} v92_upstream_survivor_t;

typedef struct {
    bool initialized;
    v92_cpd_frame_t cpd;
    v92_upstream_profile_t profile;
    v92_upstream_rx_state_t data;
    double metric[16];
    v92_upstream_survivor_t history[V92_UPSTREAM_TRELLIS_HISTORY][16];
    uint64_t groups;
    double decided[V92_UPSTREAM_INTERVALS];
    uint8_t convolutional_state; /* end of the last emitted frame */
    /* Observed x(n) and v(n), for stripping 6.4.2's feedback from a
     * precoded CPd (see v92_upstream_wave_decode_viterbi_frame()). */
    double x_history[V92_CPD_MAX_TAPS];
    double v_history[V92_CPD_MAX_TAPS];
} v92_upstream_trellis_t;

/* init copies the profile and the acquired B1u state; all state is per call.
 * feed consumes exactly 12 symbols. Return 0 while filling the traceback,
 * 1 for a source frame, -1 for an erasure, or -2 for invalid input (not
 * consumed). An erasure advances the source clock by K bits and supplies
 * idle ones to abort a damaged HDLC frame, never a claimed valid payload.
 * There is no synthetic tail flush: frames lacking lookahead stay pending. */
bool v92_upstream_trellis_init(v92_upstream_trellis_t *state,
                               const v92_cpd_frame_t *cpd,
                               const v92_upstream_wave_rx_t *initial);
int v92_upstream_trellis_feed(v92_upstream_trellis_t *state,
                              const double samples[V92_UPSTREAM_INTERVALS],
                              uint8_t *bits_out, int bits_max);

#ifdef __cplusplus
}
#endif

#endif /* V92_UPSTREAM_DATA_H */
