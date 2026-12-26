/* V.92 8.5/8.6 and 9.5.2: analogue Phase-3 controller.
 * RX is calibrated, symbol-clock 8 kHz linear PCM from the network D/A.
 * TX is 16 kHz linear PCM so 9.5.2.1.7's 24.5T interval is representable.
 * This initial front end is an ideal sample/hold, not a bandlimited analogue
 * line model. Nonzero MD and nonzero Jp fractional corrections are rejected
 * explicitly until their waveform generators are available. No G.711
 * encoding occurs in the transmitter; the network codec belongs outside.
 */
#ifndef V92_ANALOGUE_PHASE3_H
#define V92_ANALOGUE_PHASE3_H
#include "v90.h"
#include "vpcm_cp.h"
#include "v92_analogue_phase4.h"

typedef enum {
    V92A_SILENCE, V92A_RU, V92A_RU_BAR, V92A_TRN1U, V92A_JA,
    V92A_WAIT_JD, V92A_SU, V92A_SU_BAR, V92A_WAIT_JP,
    V92A_SU_FINAL, V92A_DIL,
    V92A_CPT, V92A_E1U, V92A_PHASE4, V92A_FAILED
} v92a_stage_t;

typedef struct v92a_s v92a_t;
typedef struct {
    v90_law_t law;
    int u_info;
    int md_units;
    unsigned round_trip_symbols; /* measured delay at 8000 Hz; zero for local bearer */
    double lu;
    double digital_max_tx_dbm0;
    v90_dil_desc_t dil;
    uint32_t upstream_rate_mask; /* Table 20, 19 bits for 24000..48000 */
    int downstream_max_drn;      /* +MS receive cap as a CPu drn; zero for none */
    bool cleardown;              /* 9.11: send drn = 0 in this side's CPu */
    /* Compare Phase 3's slot levels with tolerance (V.90 §8.4.4) even on a
     * G.711 bearer: behind a codec on a two-wire line the received Ucode
     * wanders by a step, as the V.90 analogue role already allows.  0 keeps
     * the exact digital-bearer test.  v92a_init_line() always tolerates. */
    bool tolerant_slots;
} v92a_config_t;

/* Symbols of unusable Sd that v92a_init_line() reads as the 9.3.2.4
 * transition being rung through: the line front end's 32 T/2 equaliser taps
 * (16 symbols) plus its 16 half-sample interpolator radius (8 symbols). */
#define V92A_SD_STRADDLE_SYMBOLS 24

v92a_t *v92a_init(const v92a_config_t *cfg);
/* Same protocol with level tolerances for an equalized analogue line. */
v92a_t *v92a_init_line(const v92a_config_t *cfg);
/* Equalizer feedback: 0 = Sd acquisition, 1 = constant-level TRN1d/Jd/Jp,
 * 2 = multilevel/DIL/final training. Decisions refer to the last RX symbol. */
int v92a_rx_training(const v92a_t *s);
double v92a_rx_decision(const v92a_t *s);
double v92a_rx_tolerance(const v92a_t *s);
void v92a_free(v92a_t *s);
int v92a_tx(v92a_t *s, int16_t *samples, int count); /* 16000 Hz */
void v92a_rx(v92a_t *s, const int16_t *samples, int count); /* 8000 Hz */
v92a_stage_t v92a_stage(const v92a_t *s);
const char *v92a_failure(const v92a_t *s);
const vpcm_cp_frame_t *v92a_cpt(const v92a_t *s);
v92a4_t *v92a_phase4(v92a_t *s);
int v92a_final_e1u_sign(const v92a_t *s);

#endif
