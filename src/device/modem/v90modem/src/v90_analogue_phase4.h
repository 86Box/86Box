/*
 * v90_analogue_phase4.h — the analogue modem's Phase 4 receiver (§9.4.2).
 *
 * Phase 3's receiver read signals that carry one bit on the sign of one
 * codeword.  Phase 4's do not: from TRN2d onwards the digital modem is using
 * the §5.4 modulus encoder over the constellation *this side* named in CPt, so
 * reading it means running that mapping backwards.  v90_demap_shaped_frame()
 * already does exactly that — it is the same function the offline decoders
 * use — so this module's job is to find the frame grid, keep the shaping and
 * descrambler state across it, and turn the resulting bit stream into the
 * three things §9.4.2 is conditional on.
 *
 * The signals (§8.6):
 *
 *   Ri      §8.6.4 — six codewords at Ucode(U_INFO) with the sign pattern
 *                    + + + − − −, repeated.  R̄i is the same six with the
 *                    pattern reversed, sent for exactly 24T (four repetitions)
 *                    before TRN2d.  Neither is differentially encoded, and the
 *                    NOTE requires the receiver to detect them "regardless of
 *                    their polarity" — so what is detected is the *transition*,
 *                    not either pattern's absolute sign.
 *   TRN2d   §8.6.5 — scrambled ones through the CPt constellation, at least
 *                    2040T, an integer multiple of 6 symbols.  The scrambler
 *                    and shaping state are zero at its first frame, which is
 *                    what makes the whole of Phase 4 decodable from here.
 *   MP      §8.6.3 — a Table 16 frame in the same mapping, opening with 17
 *                    sync ones.  MP′ is MP with bit 33 set.
 *   Ed      §8.6.2 — two data frames of scrambled zeroes, ending MP.
 *
 * Ri's Ucode is taken off the wire, not computed from U_INFO, for the reason
 * given at length in v90_analogue_rx.c: this peer does not honour U_INFO for
 * Sd or TRN1d, and §8.6.4 gives no reason to expect it to here.
 */
#ifndef V90_ANALOGUE_PHASE4_H
#define V90_ANALOGUE_PHASE4_H

#include <stdbool.h>
#include <stdint.h>

#include "v90.h"
#include "v90_dil_measure.h"
#include "vpcm_cp.h"

typedef enum {
    V90A4_RX_HUNT_R = 0,    /* looking for §8.6.4's six-codeword sign pattern */
    V90A4_RX_R,             /* Ri acquired, tracking it */
    V90A4_RX_R_BAR,         /* §9.4.2.2 transition seen; R̄i running */
    V90A4_RX_TRN2D,         /* §8.6.5, demapping to ones */
    V90A4_RX_MP,            /* §8.6.3 Table 16 frames */
    V90A4_RX_B1D,           /* §8.6.1: 48 CP-mapped all-ones frames */
    V90A4_RX_DATA,          /* §9.4.1.5: negotiated downstream data */
    V90A4_RX_RR_RD,         /* §9.6.2.2.1: tracking Rd */
    V90A4_RX_RR_R_BAR,      /* §9.6.2.2.2: 24T R̄d */
    V90A4_RX_RR_RT,         /* §9.6.2.1.7: tracking Rt after CPs */
    V90A4_RX_RR_RT_BAR,     /* §9.6.2.1.8: 24T R̄t */
    V90A4_RX_BAD_B1D,       /* startup B1d failed validation */
} v90_analogue_phase4_rx_stage_t;

#define V90A4_RX_EVENT_R          (1u << 0)  /* Ri acquired */
#define V90A4_RX_EVENT_R_BAR      (1u << 1)  /* §9.4.2.2 Ri-to-R̄i transition */
#define V90A4_RX_EVENT_TRN2D      (1u << 2)  /* TRN2d demapping to ones */
#define V90A4_RX_EVENT_MP         (1u << 3)  /* §9.4.2.3 a valid MP frame */
#define V90A4_RX_EVENT_MP_PRIME   (1u << 4)  /* §9.4.2.4 MP with bit 33 set */
#define V90A4_RX_EVENT_ED         (1u << 5)  /* §8.6.2 Ed */
#define V90A4_RX_EVENT_B1D        (1u << 6)  /* first valid §8.6.1 B1d frame */
#define V90A4_RX_EVENT_DATA       (1u << 7)  /* all 48 B1d frames received */
#define V90A4_RX_EVENT_RD         (1u << 8)  /* §9.6.2.2.1 Rd acquired */
#define V90A4_RX_EVENT_RD_BAR     (1u << 9)  /* §9.6.2.2.2 Rd→R̄d */
#define V90A4_RX_EVENT_RT         (1u << 10) /* §9.6.2.1.7 Rt acquired */
#define V90A4_RX_EVENT_RT_BAR     (1u << 11) /* §9.6.2.1.8 Rt→R̄t */
#define V90A4_RX_EVENT_CLEARDOWN  (1u << 12) /* §9.7 MP drn=0 */
#define V90A4_RX_EVENT_BAD_B1D    (1u << 13) /* startup B1d failed validation */

/* Table 16, the fields §9.4.2.4 acts on. */
typedef struct {
    bool     type1;             /* bit 18: precoder coefficients present */
    uint8_t  max_drn;           /* bits 24:27 — analogue-to-digital rate cap */
    uint8_t  trellis;           /* bits 29:30 */
    bool     nonlinear;         /* bit 31 */
    bool     expanded_shaping;  /* bit 32 */
    bool     acknowledge;       /* bit 33 — this is an MP′ */
    uint16_t rate_mask;         /* bits 36:48 — 4800 … 33600 */
    /* Table 16 Type 1, signed two's-complement precoder coefficients.  These
     * seed the analogue modem's V.34 upstream transmitter before B1. */
    int16_t  precoder[3][2];    /* [h(1)..h(3)][real, imaginary] */
} v90_analogue_mp_t;

typedef struct v90_analogue_phase4_s v90_analogue_phase4_t;

typedef struct {
    v90_law_t law;
    int       u_info;           /* what INFO1a announced; a hint, not a rule */
    /*
     * The CPt this side is transmitting.  §8.6.5 and §8.6.3 both map TRN2d and
     * MP with it, so without it nothing after R̄i can be read at all — which is
     * why Phase 4 cannot start until the measurement has produced one.
     */
    vpcm_cp_frame_t cpt;
    /* §8.6.1 and data mode switch to CP and reset all mapper state after Ed. */
    vpcm_cp_frame_t cp;
    /*
     * Fractional tolerance for comparing §8.6.4's Ri level, in LEVEL rather
     * than by Ucode.  0 keeps the exact comparison, which is right on the
     * digital bearer where the RTP payload IS the DS0.  On a two-wire line the
     * recovered Ucode wanders by one constantly, so requiring 12 identical
     * Ucodes never holds and Ri is never acquired -- see the hunt.
     */
    double    level_tolerance;
} v90_analogue_phase4_config_t;

v90_analogue_phase4_t *v90_analogue_phase4_init(const v90_analogue_phase4_config_t *cfg);
void v90_analogue_phase4_free(v90_analogue_phase4_t *s);

/* Consume received G.711 codewords.  Returns the events raised. */
unsigned v90_analogue_phase4_put(v90_analogue_phase4_t *s,
                                 const uint8_t *codewords,
                                 int count);

/* Shared V.PCM training demapper seam. A control receiver consumes each
 * decoded six-symbol frame and returns true on a CRC-valid acknowledged
 * control message; this arms frame-aligned Ed/B1d reception. V.90 MP remains
 * the default when no handler is installed. */
typedef bool (*vpcm_training_control_handler_t)(void *user, const uint8_t *bits, int count);
void v90_analogue_phase4_set_control_receiver(v90_analogue_phase4_t *s,
        vpcm_training_control_handler_t handler, void *user);

v90_analogue_phase4_rx_stage_t v90_analogue_phase4_stage(const v90_analogue_phase4_t *s);
const char *v90_analogue_phase4_stage_name(v90_analogue_phase4_rx_stage_t stage);

int v90_analogue_phase4_r_symbols(const v90_analogue_phase4_t *s);
int v90_analogue_phase4_trn2d_symbols(const v90_analogue_phase4_t *s);
/* Initial V.90 TRN2d, with at least half of its six-symbol frames demapped. */
bool v90_analogue_phase4_initial_trn2d_errors(const v90_analogue_phase4_t *s,
                                            int *errors, int *bits);
/* Allowed receive Ucodes for the next mapped symbol; capacity must be 128.
 * Zero means no mapped-symbol grid yet: use the unrestricted acquisition
 * slicer. Follows CPt/CP, per-interval DFI and corresponding codec masks. */
int v90_analogue_phase4_slicer_ucodes(const v90_analogue_phase4_t *s,
                                      uint8_t *out, int capacity);

/*
 * Every Ucode that can arrive `ahead` codewords after the next one this
 * receiver will consume, as far as it knows now -- for a detector that decides
 * with delay (v90_analogue_pr4.h) and so must name a symbol's candidates
 * before this receiver has seen the codewords in between.  The answer changes
 * when the stage does (R̄i found fixes TRN2d's grid; Ed passed brings in CP),
 * and the detector re-decides its pending symbols then.  capacity must be 128.
 */
int v90_analogue_phase4_ucodes_ahead(const v90_analogue_phase4_t *s, int ahead,
                                     uint8_t *out, int capacity);

int v90_analogue_phase4_mp_frames(const v90_analogue_phase4_t *s);
/* The most recent MP that passed Table 16's structure and CRC, or NULL. */
const v90_analogue_mp_t *v90_analogue_phase4_mp(const v90_analogue_phase4_t *s);
/* Frames whose codewords were not in the CPt constellation.  A digital modem
 * that ignored CPt produces nothing else, which is a different failure from
 * one that has not started transmitting. */
int v90_analogue_phase4_demap_failures(const v90_analogue_phase4_t *s);
/* Codewords the level-tolerant slicer moved to the nearest constellation
 * point before the demap (0 with level_tolerance 0). */
int v90_analogue_phase4_sliced_codewords(const v90_analogue_phase4_t *s);
/* Breakdown of the above.  A codeword outside the named constellation says the
 * far end is not using the points we asked for; a modulus overflow says every
 * codeword was legal but the frame addressed more than K bits' worth of them,
 * which is also what a locally over-wide CP produces. */
int v90_analogue_phase4_demap_out_of_constellation(
        const v90_analogue_phase4_t *s);
int v90_analogue_phase4_demap_modulus_overflow(const v90_analogue_phase4_t *s);
/* How much of TRN2d demapped to §8.6.5's ones. */
int v90_analogue_phase4_trn2d_ones(const v90_analogue_phase4_t *s);
/* §8.6.1 progress and decoded data bits.  Bits are returned unpacked, oldest
 * first; B1d's known ones are validated but are never delivered as data. */
int v90_analogue_phase4_b1d_frames(const v90_analogue_phase4_t *s);
int v90_analogue_phase4_b1d_bit_errors(const v90_analogue_phase4_t *s);
int v90_analogue_phase4_rate_renegotiations(const v90_analogue_phase4_t *s);
/* Arm §9.6.2.1's optional CPs/echo-reconditioning cycle before local S. */
bool v90_analogue_phase4_start_rate_renegotiation(v90_analogue_phase4_t *s,
                                                   bool silence_request);
/* Replace the data-mode CP this receiver demaps B1d and data with -- a
 * CP redesigned after TRN2d (V.92 CPu).  Accepted only before B1d and only
 * for a CP whose K its moduli can carry. */
bool v90_analogue_phase4_set_cp(v90_analogue_phase4_t *s,
                                const vpcm_cp_frame_t *cp);
int v90_analogue_phase4_get_data_bits(v90_analogue_phase4_t *s,
                                      uint8_t *bits, int max_bits);

/* V.90 §9.6: the CP a rate renegotiation offers, installed when the data
 * mapper stops (the renegotiation's TRN2d/MP mapper starts), so data on the
 * old CP is never demapped with the new one.  B1d then uses it. */
bool v90_analogue_phase4_set_rr_cp(v90_analogue_phase4_t *s,
                                   const vpcm_cp_frame_t *cp);

/* The downstream noise behind a codec, from codeword flips off the
 * TRN2d/MP/B1d/data grids so far (v90_dil_codec_flip_sigma()).  0 when no
 * flip was seen, which is also the answer on a linear input whose slicer
 * hands this receiver grid points only.  *flips_out may be NULL. */
double v90_analogue_phase4_codec_sigma(const v90_analogue_phase4_t *s,
                                       unsigned *flips_out);

/*
 * Thin `cp` so every neighbouring pair keeps `sigmas` x `sigma` to its
 * decision boundary -- the codec's threshold when `codec`
 * (v90_dil_codec_pair_margin()), half the spacing otherwise -- and the
 * smallest point keeps it to its own negative.  Then lowers drn until
 * §5.4.3's 2^K <= prod(Mi) holds.  Thinning only removes points, so the
 * result stays a subset of whatever CP/CPt rules the input met (§8.5.2).
 * Returns the points removed, or -1 (cp unchanged) if nothing usable is left.
 */
int v90_analogue_phase4_thin_cp(vpcm_cp_frame_t *cp, v90_law_t law,
                                double sigma, double sigmas, bool codec);

/*
 * §5.4.1's K for a CP frame — the bits that enter the modulus encoder, which
 * is the number both mappers have to agree on and the only one that can be
 * checked against the frame itself.  Table 14 bit 19 says which rate encoding
 * the frame uses (D = drn + 8 for a CPt, drn + 20 for a CP) and Sr says how
 * many of the six sign bits are shaping redundancy, so K = D - (6 - Sr).
 *
 * Returns -1 when the frame is not one a digital modem could act on: §5.4.3's
 * 2^K <= prod(Mi) fails, or a CPt's K is outside Table 17's 6 to 24.
 */
int v90_analogue_phase4_cp_k(const vpcm_cp_frame_t *cp);

/*
 * Build the CPt and CP frames a measured DIL implies (§8.5.2).
 *
 * CPt names the constellation the digital modem trains on and CP the one it
 * uses in data mode, and §8.5.2 caps CP's average power at 3 dB above CPt's.
 * Table 14 encodes their rates differently — (drn+20) for CP against (drn+8)
 * for CPt — so the same line rate is a different drn in each, and conflating
 * them puts the digital modem's mapper on a different number of bits per frame
 * than its receiver is decoding.
 *
 * `max_tx_dbm0` is INFO0d bits 33:37 in dBm0 and applies §8.5.2/Table 15
 * to CP's data-mode constellation.  Pass 0 only when that capability was not
 * received (the offline-test/unbounded case).
 *
 * `shaping_redundancy` is §5.4.5's Sr, which this side chooses: 0 disables
 * spectral shaping, 1 to 3 enable it and spend that many sign bits on it.  It
 * has to be decided here rather than stamped on afterwards, because it moves
 * both halves of the rate — S = 6 - Sr sign bits carry data, and K grows by Sr.
 * `shaping_lookahead` is Table 14's ld, which §8.5.2 requires to be consistent
 * with the digital modem's maximum in Jd bits 49:50; it must be 0 when Sr is,
 * there being no shaping to look ahead for.
 */
bool v90_analogue_phase4_build_cp(const v90_dil_measurement_t *m,
                                  v90_law_t law,
                                  double max_tx_dbm0,
                                  int shaping_redundancy,
                                  int shaping_lookahead,
                                  vpcm_cp_frame_t *cpt_out,
                                  vpcm_cp_frame_t *cp_out,
                                  double *margin_out);

/* V.250 6.4.1: lower CP to at most `max_drn` (0 = no cap).  The same Mi with a
 * smaller drn only shrinks K, so 2^K <= prod(Mi) (§5.4.3) still holds. */
void v90_analogue_phase4_cap_cp(vpcm_cp_frame_t *cp, int max_drn);

/* §9.3.2.8 permits a zero-length DIL.  With no measurement to derive a
 * constellation from, offer a deliberately conservative low-level set that
 * supports the minimum downstream rate and obeys every Table-14 constraint. */
bool v90_analogue_phase4_build_zero_dil_cp(v90_law_t law,
                                           int shaping_redundancy,
                                           int shaping_lookahead,
                                           vpcm_cp_frame_t *cpt_out,
                                           vpcm_cp_frame_t *cp_out);

#endif
