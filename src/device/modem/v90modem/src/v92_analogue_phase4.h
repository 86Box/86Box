/* V.92 9.6.2: analogue final training, and 9.8.2.2's answer to the digital
 * modem's rate renegotiation (Rd seen in data mode: Ru/R-bar-u, TRN2u from
 * a reset scrambler, SUVu/CPu, E2u, B1u). Calibrated 8 kHz linear PCM.
 * lu is 3.8's LU: TRN2u's level and, per Table 30, the scale of the
 * data-mode signal, which goes out as LU x G x v.
 * The network codec is outside this endpoint. Supports the implemented
 * 16-state upstream encoder; unsupported CPd profiles fail explicitly. */
#ifndef V92_ANALOGUE_PHASE4_H
#define V92_ANALOGUE_PHASE4_H
#include "v90_analogue_phase4.h"
#include "v92_phase4_decode.h"
typedef struct v92a4_s v92a4_t;
typedef enum { V92A4_WAIT, V92A4_TRN, V92A4_SUV, V92A4_CP,
               V92A4_E, V92A4_B1, V92A4_DATA, V92A4_FAILED,
               V92A4_CLEARDOWN /* 9.11: go on-hook */,
               V92A4_RU        /* 9.8.2.2.2: Ru, R-bar-u */ } v92a4_stage_t;
v92a4_t *v92a4_init(const v90_analogue_phase4_config_t *cfg,
                     int points, double lu, uint32_t rate_mask, unsigned round_trip_symbols);
void v92a4_free(v92a4_t *s);
void v92a4_start(v92a4_t *s, int preceding_e1u_sign);
int v92a4_tx(v92a4_t *s, int16_t *samples, int count);
void v92a4_rx(v92a4_t *s, const int16_t *samples, int count);
v92a4_stage_t v92a4_stage(const v92a4_t *s);
bool v92a4_downstream_ready(const v92a4_t *s);
const v92_cpd_frame_t *v92a4_cpd(const v92a4_t *s);
/* Payload source is read only after all 48 B1u frames. NULL sends marks. */
void v92a4_set_data_source(v92a4_t *s, int (*get_bit)(void *), void *user);
int v92a4_get_data_bits(v92a4_t *s, uint8_t *bits, int capacity);
int v92a4_downstream_rate(const v92a4_t *s);
/* RMS TRN2d decision noise, G.711 linear: what CPu was designed against. */
double v92a4_trn2d_sigma(const v92a4_t *s);
const char *v92a4_failure(const v92a4_t *s);
/* 9.11 (Amd.1 item 6): a CPd with drn = 0 is the digital modem clearing
 * down -- answered with an acknowledged CPu, then V92A4_CLEARDOWN 100 ms +
 * RTD/2 later.  Configuring cfg->cp.drn = 0 makes this side the initiator:
 * V92A4_CLEARDOWN on an acknowledged CPd or 100 ms + RTD after its CPu. */
/* 9.11: request data-mode cleardown via 9.8, or query release readiness. */
bool v92a4_request_cleardown(v92a4_t *s);
bool v92a4_cleardown(const v92a4_t *s);
/* V.92 9.8.2.2: rate renegotiations answered so far, and whether one is in
 * progress (from R-bar-d to the new B1u).  Data stays V92A4_DATA's until Ru
 * starts and again from the new B1u's end. */
int v92a4_renegotiations(const v92a4_t *s);
bool v92a4_renegotiating(const v92a4_t *s);
double v92a4_rx_decision(const v92a4_t *s);
double v92a4_rx_tolerance(const v92a4_t *s);
#endif
