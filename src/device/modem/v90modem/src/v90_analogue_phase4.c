/*
 * v90_analogue_phase4.c — the analogue modem's Phase 4 receiver (§9.4.2).
 *
 * See v90_analogue_phase4.h for the signals.  The shape of this file is set by
 * one fact: everything after R̄i is mapped through §5.4 with the CPt this side
 * chose, so from that point the receiver is not looking at signs any more, it
 * is running the modulus mapper backwards.  v90_demap_shaped_frame() is that
 * inverse, and it needs three things kept exactly right across the whole of
 * Phase 4 -- the six-symbol frame grid, the §5.3 descrambler, and the §5.4.5
 * shaping state.  §8.6.5 zeroes the last two at TRN2d's first frame, and
 * §8.6.4's R̄i is 24T, a whole number of frames, which fixes the first.
 *
 * So the only thing that has to be *found* here is R, and after that the whole
 * phase is counted rather than searched.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <spandsp.h>

#include "v90_analogue_phase4.h"
#include "v91.h"

/* §8.6.4: R and R̄ are six-symbol sequences; R̄ is exactly four repetitions. */
#define R_PERIOD            6
/* §5.4: a data frame is six symbols (the size of `frame` below). */
#define P4_FRAME_LEN        6
#define R_BAR_SYMBOLS       24
/* Symbols of history the R hunt matches against — two whole periods.  §9.4.1.1
 * sends Ri for at least 192T, so there is no shortage of them. */
#define R_HISTORY           12
/*
 * Consecutive symbols at the opposite polarity that call §9.4.2.2's transition.
 *
 * Two whole periods, not half of one.  §8.6.4's R̄ reverses *every* sign, so a
 * genuine reversal disagrees on every symbol; a slipped or repeated octet
 * shifts the alignment instead, which disagrees on some slots and agrees on
 * others.  Measured on the card's Ri -- 80 000 runs of exactly three signs with
 * 24 anomalies in thirty seconds -- a three-symbol test fires on those
 * anomalies and reports a transition that never happened.
 */
#define R_REVERSAL_SLOTS    12

/* §9.4.1.2 sends TRN2d for at least 2040T; MP is not looked for before then
 * (§9.4.1.3 allows up to 2000 ms). */
#define TRN2D_MIN_SYMBOLS   2040
/* Plain bits kept while hunting MP's sync run.  Two Type-1 MP frames' worth. */
#define MP_BIT_WINDOW       512
/* §8.6.3 Table 16: Type 0 runs to bit 85 plus fill, Type 1 to bit 187. */
#define MP_TYPE0_BITS       86
#define MP_TYPE1_BITS       188
#define MP_SYNC_BITS        17
/* §8.6.2 and §8.6.1 have exact whole-data-frame lengths. */
#define ED_FRAMES           2
#define B1D_FRAMES          48
#define DATA_BIT_QUEUE      16384

struct v90_analogue_phase4_s {
    v90_analogue_phase4_config_t cfg;
    vpcm_training_control_handler_t control_handler;
    void *control_user;
    bool control_ed_armed;
    v90_analogue_phase4_rx_stage_t stage;

    int64_t  index;

    /* R acquisition (§8.6.4): two whole periods of history to match against. */
    uint8_t  hist_sign[R_HISTORY];
    int      hist_ucode[R_HISTORY];
    int      hist_len;
    int      r_ucode;
    /* The level each of R's six slots arrived at, for the level-tolerant
     * comparison: on a two-wire line they are NOT one level -- see the hunt. */
    int      r_slot_ucode[R_PERIOD];
    int      r_level_misses;        /* consecutive R-signed symbols off level */
    int      r_phase;               /* index%6 holding slot 0 */
    int      r_polarity;            /* sign seen in slot 0 when R was acquired */
    int      r_symbols;
    int      r_reversed_slots;
    int      r_bar_symbols;

    /* §5.4 demapping, from TRN2d onwards. */
    int      bits_per_frame;
    uint8_t  frame[6];
    int      frame_fill;
    uint32_t descramble_reg;
    /* §5.4.5: with Sr = 0 the signs are §5.4.5.1's differential chain and
     * there is no shaper; with Sr = 1 to 3 they come out of the shaper and
     * `prev_sign` is unused.  One of the two is live, decided by the CPt. */
    int      prev_sign;
    v90_shaped_rx_state_t shaper;
    int      trn2d_symbols;
    int      trn2d_ones;
    int      trn2d_initial_bits;
    int      trn2d_initial_errors;
    bool     trn2d_broke;
    int      demap_failures;
    /* Why a frame failed.  "Not in the constellation" and "the modulus value
     * needs more than K bits" are different findings about the far end and
     * were previously indistinguishable -- see the note at the failure site. */
    int      demap_out_of_constellation;
    int      demap_modulus_overflow;
    /* Codewords the line slicer moved to a different constellation point. */
    int      sliced_codewords;

    /* Plain bits, as a sliding window for the MP hunt. */
    uint8_t  bits[MP_BIT_WINDOW];
    int      bit_len;
    int      ones_run;          /* §8.6.3's sync run, seen from the far side */
    int      mp_candidate;      /* frame start implied by a start bit, or -1 */
    bool     mp_seen;
    int      ed_zero_frames;

    /* §8.6.1/data mode uses CP, with state reset independently of CPt. */
    int      b1d_frames;
    int      b1d_bit_errors;
    uint8_t  data_bits[DATA_BIT_QUEUE];
    int      data_rd;
    int      data_wr;
    int      data_count;
    uint64_t data_dropped;

    /* V.90 §9.6.2.2: data-mode Rd/R̄d acquisition. */
    int      rd_candidate_frames;
    int      rd_polarity;
    int      rd_symbols;
    int      rd_bar_symbols;
    int      rate_renegotiations;
    bool     renegotiation_training;
    /* §8.6/§8.6.5: what a renegotiation's TRN2d/MP/Ed are mapped with --
     * CPt's constellations and K, the data mode's (CP's) spectral shaping. */
    vpcm_cp_frame_t rr_training;
    bool     silence_cycle;

    int      mp_frames;
    v90_analogue_mp_t mp;
    bool     mp_valid;

    /* Codeword flips off the mapping grid (v90_analogue_phase4_codec_sigma()),
     * kept for the call so a §9.6 CP sees the data mode before it. */
    double   flip_up[128];
    double   flip_down[128];
    unsigned flips;
    bool     rr_cp_pending;
    vpcm_cp_frame_t rr_cp;
};

int v90_analogue_phase4_slicer_ucodes(const v90_analogue_phase4_t *s,
                                      uint8_t *out, int capacity)
{
    if (!s || !out || capacity < 128) return 0;
    const vpcm_cp_frame_t *cp;
    switch (s->stage) {
    case V90A4_RX_TRN2D:
    case V90A4_RX_MP:
        cp = s->renegotiation_training ? &s->rr_training : &s->cfg.cpt;
        break;
    case V90A4_RX_B1D:
    case V90A4_RX_DATA:
        cp = &s->cfg.cp;
        break;
    default:
        return 0; /* Ri acquisition has not established the mapping grid. */
    }
    /* V.90 §§5.4.4, 8.6.1/8.6.5: slice against the constellation of the
     * NEXT frame interval, switching CPt to CP at the Ed/B1d boundary. */
    int c = cp->dfi[s->frame_fill];
    if (c >= cp->constellation_count) return 0;
    const uint8_t *mask = cp->codec_constellations_differ
        ? cp->codec_masks[c] : cp->masks[c];
    int n = 0;
    for (int u = 0; u < 128; u++)
        if (vpcm_cp_mask_get(mask, u)) out[n++] = (uint8_t)u;
    return n;
}

/* OR the receive mask of `cp` at frame slot `slot` into `on`. */
static void or_slot_mask(const vpcm_cp_frame_t *cp, int slot, bool on[128])
{
    int c = cp->dfi[slot];
    const uint8_t *mask;

    if (c >= cp->constellation_count)
        return;
    mask = cp->codec_constellations_differ ? cp->codec_masks[c] : cp->masks[c];
    for (int u = 0; u < 128; u++)
        if (vpcm_cp_mask_get(mask, u))
            on[u] = true;
}

/* Set the highest-power Ucode of `cp`'s receive mask at frame slot `slot`:
 * §8.6.4's Rd (CP) and Rt (CPt) use that one point per data frame interval. */
static void or_slot_highest(const vpcm_cp_frame_t *cp, int slot, bool on[128])
{
    int c = cp->dfi[slot];
    const uint8_t *mask;

    if (c >= cp->constellation_count)
        return;
    mask = cp->codec_constellations_differ ? cp->codec_masks[c] : cp->masks[c];
    for (int u = 127; u >= 0; u--) {
        if (vpcm_cp_mask_get(mask, u)) {
            on[u] = true;
            return;
        }
    }
}

int v90_analogue_phase4_ucodes_ahead(const v90_analogue_phase4_t *s, int ahead,
                                     uint8_t *out, int capacity)
{
    bool on[128] = {false};
    const vpcm_cp_frame_t *training;
    int n = 0;

    if (!s || !out || capacity < 128 || ahead < 0)
        return 0;
    training = s->renegotiation_training ? &s->rr_training : &s->cfg.cpt;
    switch (s->stage) {
    case V90A4_RX_HUNT_R:
    case V90A4_RX_R:
        /* §8.6.4: Ri, and then R̄i, on U_INFO.  When R̄i is found the frame
         * grid is known, and a delayed detector must be told (its symbols
         * past R̄i were decided against this). */
        on[s->cfg.u_info & 0x7F] = true;
        break;
    case V90A4_RX_R_BAR: {
        int remaining = R_BAR_SYMBOLS - s->r_bar_symbols;

        if (ahead < remaining)
            on[s->cfg.u_info & 0x7F] = true;
        else
            or_slot_mask(training, (ahead - remaining)%6, on);
        break;
    }
    case V90A4_RX_TRN2D:
        /* §8.6.5: TRN2d is mapped through CPt, and MP follows on CPt. */
        or_slot_mask(training, (s->frame_fill + ahead)%6, on);
        break;
    case V90A4_RX_MP:
        /*
         * MP and Ed are CPt (§8.6.2, §8.6.3), but B1d is CP (§8.6.1) and
         * starts 12 symbols after Ed -- which a delayed detector reaches long
         * before this receiver has seen Ed.  Offering only CPt there was a
         * deadlock: B1d's CP-only points had no candidate, the 1 - D^2 path
         * through them corrupted Ed behind them, Ed was never recognised and
         * CP never came in (v90-dfe4 attempt 1, replayed).  So both here; the
         * stage change at Ed narrows it to CP.
         */
        or_slot_mask(training, (s->frame_fill + ahead)%6, on);
        or_slot_mask(&s->cfg.cp, (s->frame_fill + ahead)%6, on);
        break;
    case V90A4_RX_B1D:
    case V90A4_RX_DATA:
        or_slot_mask(&s->cfg.cp, (s->frame_fill + ahead)%6, on);
        break;
    case V90A4_RX_RR_RD:
        /*
         * §8.6.4: Rd is R on the highest-power point of each data frame
         * interval of CP, and R̄d (same points, signs inverted) can start on
         * any frame boundary.  Offering more than that was the reason Rd
         * never ended: with U_INFO in the set the detector decided Rd as
         * ±78 against a true ±68/67 (v90-pr4-1, replayed), so no frame
         * matched r_frame_polarity(), R̄d was never counted, and the digital
         * modem's §9.6.1 timeout retrained the call.
         */
        or_slot_highest(&s->cfg.cp, (s->frame_fill + ahead)%6, on);
        break;
    case V90A4_RX_RR_R_BAR: {
        /* §9.6.1.2.2: 24T of R̄d, then optional TRN2d and MP on CPt's
         * constellations (§8.6.5, start_training_mapper()). */
        int remaining = R_BAR_SYMBOLS - s->rd_bar_symbols - s->frame_fill;

        if (ahead < remaining)
            or_slot_highest(&s->cfg.cp, (s->frame_fill + ahead)%6, on);
        else
            or_slot_mask(&s->rr_training, (s->frame_fill + ahead)%6, on);
        break;
    }
    case V90A4_RX_RR_RT:
        /* §9.6.1.2.5-.6: Ucode-0 silence after Ed, then Rt on CPt's
         * highest point per data frame interval. */
        if (s->rd_symbols == 0)
            on[0] = true;
        or_slot_highest(&s->cfg.cpt, (s->frame_fill + ahead)%6, on);
        break;
    case V90A4_RX_RR_RT_BAR: {
        /* 24T of R̄t, then MP (§9.6.1.2.6, §9.4.1.4). */
        int remaining = R_BAR_SYMBOLS - s->rd_bar_symbols - s->frame_fill;

        if (ahead < remaining)
            or_slot_highest(&s->cfg.cpt, (s->frame_fill + ahead)%6, on);
        else
            or_slot_mask(&s->rr_training, (s->frame_fill + ahead)%6, on);
        break;
    }
    default:
        /* Anything else: everything that can arrive. */
        on[s->cfg.u_info & 0x7F] = true;
        for (int slot = 0; slot < 6; slot++) {
            or_slot_mask(&s->cfg.cpt, slot, on);
            or_slot_mask(&s->cfg.cp, slot, on);
        }
        break;
    }
    for (int u = 0; u < 128; u++)
        if (on[u])
            out[n++] = (uint8_t) u;
    return n;
}

static int codeword_sign(const v90_analogue_phase4_t *s, uint8_t c, int *ucode)
{
    int sign;

    v90_codeword_decompose(s->cfg.law, c, ucode, &sign);
    return sign;
}

static bool p4_level_tolerant(const v90_analogue_phase4_t *s);
static double p4_ucode_level(const v90_analogue_phase4_t *s, int ucode);
static void count_flips(v90_analogue_phase4_t *s, const vpcm_cp_frame_t *mapping);
static void slice_frame(v90_analogue_phase4_t *s,
                        const vpcm_cp_frame_t *mapping,
                        uint8_t out[P4_FRAME_LEN]);

/*
 * Is every codeword of the buffered six-symbol frame a member of the
 * constellation this mapping names?  §5.4.3's modulus decode rejects a frame
 * for either this or an over-large modulus value, and only this one says
 * anything about the far end's choice of points.
 */
static bool frame_ucodes_in_constellation(const v90_analogue_phase4_t *s,
                                          const vpcm_cp_frame_t *mapping)
{
    for (int i = 0; i < (int)(sizeof(s->frame)/sizeof(s->frame[0])); i++) {
        int constellation = mapping->dfi[i];
        int ucode = -1;

        (void)codeword_sign(s, s->frame[i], &ucode);
        if (ucode < 0
            || constellation >= mapping->constellation_count
            || !vpcm_cp_mask_get(mapping->masks[constellation], ucode)) {
            return false;
        }
        /*endif*/
    }
    /*endfor*/
    return true;
}

v90_analogue_phase4_t *v90_analogue_phase4_init(const v90_analogue_phase4_config_t *cfg)
{
    v90_analogue_phase4_t *s;

    if (cfg == NULL)
        return NULL;
    /*
     * Table 14: CPt's rate field is (drn + 8) bits per six-symbol frame, where
     * CP's is (drn + 20).  Using the wrong one puts this demapper on a
     * different frame length than the digital modem's mapper.  Sr comes from
     * the same frame and decides how the six sign bits carry it (§5.4.5).
     */
    if (cfg->cpt.shaping_redundancy > 3  ||  cfg->cp.shaping_redundancy > 3)
        return NULL;
    /* A CP with drn = 0 is a cleardown (V.92 9.11, Amd.1 item 6): it
     * carries no rate, so its K has nothing to agree with, and this
     * receiver never reaches the data mode that would use it. */
    if (v90_analogue_phase4_cp_k(&cfg->cpt) < 0
        || (cfg->cp.drn != 0 && v90_analogue_phase4_cp_k(&cfg->cp) < 0)
        || !cfg->cp.v90_compatibility)
        return NULL;
    if ((s = calloc(1, sizeof(*s))) == NULL)
        return NULL;
    s->cfg = *cfg;
    s->bits_per_frame = cfg->cpt.drn + 8;
    /* §8.6: "During rate renegotiation, TRN2d, MP and Ed use the spectral
     * shaping parameters as used in the preceding data mode along with the K
     * previously derived from CPt", and §8.6.5 passes TRN2d's constellation
     * in CPt -- always.  Mapping them on CP's points instead (the data-mode
     * constellation) left this receiver in TRN2d through the whole of the
     * digital modem's renegotiation, which maps on CPt (v90-rr-1). */
    s->rr_training = cfg->cpt;
    s->rr_training.shaping_redundancy = cfg->cp.shaping_redundancy;
    s->rr_training.shaping_lookahead = cfg->cp.shaping_lookahead;
    s->rr_training.shaping_a1_q1_6 = cfg->cp.shaping_a1_q1_6;
    s->rr_training.shaping_a2_q1_6 = cfg->cp.shaping_a2_q1_6;
    s->rr_training.shaping_b1_q1_6 = cfg->cp.shaping_b1_q1_6;
    s->rr_training.shaping_b2_q1_6 = cfg->cp.shaping_b2_q1_6;
    s->stage = V90A4_RX_HUNT_R;
    s->r_phase = -1;
    s->mp_candidate = -1;
    return s;
}

void v90_analogue_phase4_free(v90_analogue_phase4_t *s)
{
    free(s);
}

/* §10.1.2.3.2/V.34 over Table 16's three information blocks, which is the same
 * convention v90.c builds MP with. */
static bool mp_crc_ok(const uint8_t *bits)
{
    uint16_t crc;
    int crc_start;
    int last_data_start;
    int i;

    /* V.90 §8.6.3 Table 16: Type 0 has three 16-bit information blocks
     * following start bits 17/34/51 and its CRC at 69.  Type 1 adds six
     * coefficient/reserved blocks, through start bit 153, and puts its CRC
     * after start bit 170 at 171:186.  The old decoder always checked 69:84,
     * which can only accept Type 0 and leaves a real Type-1 peer apparently
     * transmitting TRN2d forever. */
    if (bits[18]) {
        crc_start = 171;
        last_data_start = 153;
    } else {
        crc_start = 69;
        last_data_start = 51;
    }
    crc = 0xFFFF;
    for (int start = 17; start <= last_data_start; start += 17) {
        for (int bit = start + 1; bit <= start + 16; bit++)
            crc = crc_itu16_bits(bits[bit] & 1U, 1, crc);
    }
    for (i = 0; i < 16; i++) {
        if (bits[crc_start + i] != ((crc >> i) & 1))
            return false;
    }
    return true;
}

static uint32_t get_bits(const uint8_t *bits, int first, int count)
{
    uint32_t v = 0;

    for (int i = 0; i < count; i++)
        v |= (uint32_t) (bits[first + i] & 1U) << i;
    return v;
}

/* Table 16's fixed fields.  A frame that fails these is not an MP however
 * plausible the CRC looks. */
static bool mp_structure_ok(const uint8_t *bits, int avail)
{
    int i;

    if (avail < MP_TYPE0_BITS)
        return false;
    for (i = 0; i < MP_SYNC_BITS; i++) {
        if (bits[i] != 1)
            return false;
    }
    /* Start bits 17, 34, 51, 68.  The reserved fields (19:23, 28, 35, 50,
     * 52:67) are transmitted as zero but are not interpreted by the
     * receiver (BinModem audit finding 6), so they do not gate validity. */
    if (bits[17] || bits[34] || bits[51] || bits[68])
        return false;
    /* Parameter selections, as opposed to ignored fields: maximum drn is
     * 2..14 (0 = cleardown, 1 and 15 undefined) and trellis 3 is reserved. */
    {
        uint32_t drn = get_bits(bits, 24, 4);

        if (drn == 1 || drn == 15 || get_bits(bits, 29, 2) == 3)
            return false;
    }
    if (bits[18] == 0) {
        /* Type 0: bit 85 fill. */
        if (bits[85])
            return false;
    } else {
        if (avail < MP_TYPE1_BITS)
            return false;
        /* Type 1: one start bit between every coefficient word, reserved
         * 154:169, start 170, CRC 171:186 and fill bit 187. */
        if (bits[68] || bits[85] || bits[102] || bits[119]
            || bits[136] || bits[153] || bits[170] || bits[187]) {
            return false;
        }
    }
    return mp_crc_ok(bits);
}

static void mp_decode(const uint8_t *bits, v90_analogue_mp_t *out)
{
    memset(out, 0, sizeof(*out));
    out->type1            = bits[18] != 0;
    out->max_drn          = (uint8_t) get_bits(bits, 24, 4);
    out->trellis          = (uint8_t) get_bits(bits, 29, 2);
    out->nonlinear        = bits[31] != 0;
    out->expanded_shaping = bits[32] != 0;
    out->acknowledge      = bits[33] != 0;
    out->rate_mask        = (uint16_t) get_bits(bits, 36, 13);
    if (out->type1) {
        out->precoder[0][0] = (int16_t) get_bits(bits, 52, 16);
        out->precoder[0][1] = (int16_t) get_bits(bits, 69, 16);
        out->precoder[1][0] = (int16_t) get_bits(bits, 86, 16);
        out->precoder[1][1] = (int16_t) get_bits(bits, 103, 16);
        out->precoder[2][0] = (int16_t) get_bits(bits, 120, 16);
        out->precoder[2][1] = (int16_t) get_bits(bits, 137, 16);
    }
}

/* Append one demapped plain bit, and answer whether it completed something. */
static unsigned push_bit(v90_analogue_phase4_t *s, int bit)
{
    unsigned events = 0;

    if (s->bit_len >= MP_BIT_WINDOW) {
        /* A Type-1 candidate that never completed.  Drop it rather than grow
         * the window: MP repeats, so the next frame costs nothing. */
        s->mp_candidate = -1;
        s->bit_len = 0;
    }
    /*endif*/
    s->bits[s->bit_len++] = (uint8_t) (bit & 1);

    /*
     * Find MP by Table 16's start bit, not by its sync run.
     *
     * The sync run cannot be found directly: §8.6.5's TRN2d is scrambled ones
     * and §8.6.3's MP opens with seventeen more of them, so there is no edge
     * between the two -- exactly the same problem §8.4.2's Jd sets against
     * TRN1d, and with the same answer.  Bit 17 is a zero and everything before
     * it is a one, so the first zero after seventeen or more ones is bit 17,
     * and the frame started seventeen bits earlier.
     */
    if (s->mp_candidate < 0) {
        if (bit == 0  &&  s->ones_run >= MP_SYNC_BITS) {
            s->mp_candidate = s->bit_len - 1 - MP_SYNC_BITS;
            if (s->mp_candidate < 0)
                s->mp_candidate = 0;
            /*endif*/
        }
        /*endif*/
    }
    /*endif*/
    s->ones_run = bit ? (s->ones_run + 1) : 0;

    if (s->mp_candidate >= 0) {
        const uint8_t *frame = s->bits + s->mp_candidate;
        int have = s->bit_len - s->mp_candidate;
        int need = MP_TYPE0_BITS;

        /* Bit 18 says which length to wait for (§8.6.3, Table 16). */
        if (have > 18  &&  frame[18])
            need = MP_TYPE1_BITS;
        /*endif*/
        if (have >= need) {
            if (mp_structure_ok(frame, have)) {
                mp_decode(frame, &s->mp);
                s->mp_valid = true;
                s->mp_frames++;
                s->mp_seen = true;
                if (s->stage == V90A4_RX_TRN2D)
                    s->stage = V90A4_RX_MP;
                /*endif*/
                if (s->mp.max_drn == 0) {
                    /* §9.7: drn=0 in either rate sequence is cleardown, not
                     * a failed rate negotiation or a reason to retrain. */
                    events |= V90A4_RX_EVENT_CLEARDOWN;
                } else {
                    events |= V90A4_RX_EVENT_MP;
                    if (s->mp.acknowledge)
                        events |= V90A4_RX_EVENT_MP_PRIME;
                }
                /*endif*/
            }
            /*endif*/
            /* Resolved either way: the next frame is found from its own start
             * bit, so nothing before this point is needed again. */
            s->mp_candidate = -1;
            s->bit_len = 0;
        }
    } else if (s->bit_len >= MP_BIT_WINDOW - 1) {
        /* No candidate and the window is full: keep only enough to carry the
         * ones run that a start bit would terminate. */
        memmove(s->bits, s->bits + s->bit_len - MP_SYNC_BITS, MP_SYNC_BITS);
        s->bit_len = MP_SYNC_BITS;
    }
    /*endif*/
    return events;
}

static void start_training_mapper(v90_analogue_phase4_t *s, bool renegotiation)
{
    /* §8.6: during rate renegotiation TRN2d/MP/Ed keep K from CPt (and its
     * constellations, §8.6.5) but take the data mode's spectral shaping, so
     * D = K + S with S = 6 - Sr from CP. */
    s->renegotiation_training = renegotiation;
    if (renegotiation && s->rr_cp_pending) {
        /* §9.6: the data mapper has stopped; B1d is demapped with the CP
         * this renegotiation offered. */
        s->cfg.cp = s->rr_cp;
        s->rr_cp_pending = false;
    }
    s->bits_per_frame = s->cfg.cpt.drn + 8;
    if (renegotiation)
        s->bits_per_frame += s->cfg.cpt.shaping_redundancy
                             - s->cfg.cp.shaping_redundancy;
    s->descramble_reg = 0;
    s->prev_sign = 0;
    memset(&s->shaper, 0, sizeof(s->shaper));
    s->frame_fill = 0;
    s->bit_len = 0;
    s->ones_run = 0;
    s->mp_candidate = -1;
    s->ed_zero_frames = 0;
    s->trn2d_symbols = 0;
    s->trn2d_ones = 0;
    s->trn2d_initial_bits = 0;
    s->trn2d_initial_errors = 0;
    s->trn2d_broke = false;
    s->mp_frames = 0;
    s->mp_seen = false;
    s->mp_valid = false;
    s->stage = V90A4_RX_TRN2D;
}

static void start_data_mapper(v90_analogue_phase4_t *s)
{
    /* V.90 §8.6.1: CP replaces CPt and the scrambler, differential encoder
     * and spectral-shaping memory are all initialized to zero before B1d. */
    s->bits_per_frame = s->cfg.cp.drn + 20;
    s->descramble_reg = 0;
    s->prev_sign = 0;
    memset(&s->shaper, 0, sizeof(s->shaper));
    s->frame_fill = 0;
    s->b1d_frames = 0;
    s->b1d_bit_errors = 0;
    s->stage = V90A4_RX_B1D;
}

static void queue_data_bit(v90_analogue_phase4_t *s, uint8_t bit)
{
    if (s->data_count >= DATA_BIT_QUEUE) {
        s->data_dropped++;
        return;
    }
    s->data_bits[s->data_wr] = bit & 1U;
    s->data_wr = (s->data_wr + 1)%DATA_BIT_QUEUE;
    s->data_count++;
}

/* §8.6.4 Rd/Rt are R at the highest-power point of each data/training
 * constellation interval. Return slot-0 polarity for +++---/---+++, or -1. */
static int r_frame_polarity(const v90_analogue_phase4_t *s,
                            const vpcm_cp_frame_t *constellations)
{
    int first_sign = -1;

    for (int i = 0; i < 6; i++) {
        int constellation = constellations->dfi[i];
        int highest = -1;
        int next_highest = -1;
        int ucode;
        int sign;

        if (constellation < 0
            || constellation >= constellations->constellation_count)
            return -1;
        for (int u = VPCM_CP_MASK_BITS - 1; u >= 0; u--) {
            if (vpcm_cp_mask_get(constellations->masks[constellation], u)) {
                if (highest < 0)
                    highest = u;
                else {
                    next_highest = u;
                    break;
                }
            }
        }
        sign = codeword_sign(s, s->frame[i], &ucode);
        if (ucode != highest) {
            /* V.90 §8.6.4 uses the outer point of each interval for
             * Rd/Rt. Accept its decision region on a noisy line, as
             * for data symbols. Keep the exact six-sign pattern and
             * the repeated frames that qualify the §9.6 transition. */
            if (!p4_level_tolerant(s) || next_highest < 0)
                return -1;
            double top = p4_ucode_level(s, highest);
            double half_spacing = (top - p4_ucode_level(s, next_highest))/2.0;

            if (fabs(p4_ucode_level(s, ucode) - top) > half_spacing)
                return -1;
        }
        if (i == 0)
            first_sign = sign;
        if (sign != ((i < 3) ? first_sign : !first_sign))
            return -1;
    }
    return first_sign;
}

/* Demap one complete six-codeword frame (§5.4) and feed its bits forward. */
static unsigned demap_frame(v90_analogue_phase4_t *s)
{
    const vpcm_cp_frame_t *mapping;
    uint8_t out[64];
    unsigned events = 0;
    bool data_mode;
    int n;

    /* §9.6: Rd/Rt begin on a data-frame boundary and barred R lasts 24T. */
    if (s->stage == V90A4_RX_DATA) {
        int polarity = r_frame_polarity(s, &s->cfg.cp);

        if (polarity >= 0) {
            if (s->rd_candidate_frames == 0 || polarity == s->rd_polarity) {
                s->rd_polarity = polarity;
                s->rd_candidate_frames++;
            } else {
                s->rd_polarity = polarity;
                s->rd_candidate_frames = 1;
            }
            if (s->rd_candidate_frames >= 2) {
                s->rd_symbols = 12;
                s->rd_bar_symbols = 0;
                s->stage = V90A4_RX_RR_RD;
                events |= V90A4_RX_EVENT_RD;
            }
            return events;
        }
        s->rd_candidate_frames = 0;
    } else if (s->stage == V90A4_RX_RR_RD
               || s->stage == V90A4_RX_RR_RT) {
        bool rt = (s->stage == V90A4_RX_RR_RT);
        const vpcm_cp_frame_t *set = rt ? &s->cfg.cpt : &s->cfg.cp;
        int polarity = r_frame_polarity(s, set);

        if (rt && s->rd_symbols == 0) {
            if (polarity < 0) {
                s->rd_candidate_frames = 0;
                return events;
            }
            if (s->rd_candidate_frames == 0 || polarity == s->rd_polarity) {
                s->rd_polarity = polarity;
                s->rd_candidate_frames++;
            } else {
                s->rd_polarity = polarity;
                s->rd_candidate_frames = 1;
            }
            if (s->rd_candidate_frames >= 2) {
                s->rd_symbols = 12;
                s->rd_bar_symbols = 0;
                events |= V90A4_RX_EVENT_RT;
            }
            return events;
        }
        if (polarity == s->rd_polarity) {
            s->rd_symbols += 6;
        } else if (polarity >= 0) {
            s->rd_bar_symbols += 6;
            if (s->rd_bar_symbols >= 12) {
                if (s->stage == V90A4_RX_RR_RT) {
                    s->stage = V90A4_RX_RR_RT_BAR;
                    events |= V90A4_RX_EVENT_RT_BAR;
                } else {
                    s->stage = V90A4_RX_RR_R_BAR;
                    events |= V90A4_RX_EVENT_RD_BAR;
                }
            }
        }
        return events;
    } else if (s->stage == V90A4_RX_RR_R_BAR
               || s->stage == V90A4_RX_RR_RT_BAR) {
        bool rt = (s->stage == V90A4_RX_RR_RT_BAR);
        const vpcm_cp_frame_t *set = rt ? &s->cfg.cpt : &s->cfg.cp;
        int polarity = r_frame_polarity(s, set);

        if (polarity >= 0 && polarity != s->rd_polarity)
            s->rd_bar_symbols += 6;
        if (s->rd_bar_symbols >= R_BAR_SYMBOLS) {
            s->rd_candidate_frames = 0;
            if (rt)
                s->silence_cycle = false;
            else
                s->rate_renegotiations++;
            start_training_mapper(s, true);
            events |= V90A4_RX_EVENT_TRN2D;
        }
        return events;
    }

    data_mode = (s->stage == V90A4_RX_B1D || s->stage == V90A4_RX_DATA);
    mapping = data_mode ? &s->cfg.cp
                        : s->renegotiation_training ? &s->rr_training : &s->cfg.cpt;
    count_flips(s, mapping);
    {
        uint8_t decided[P4_FRAME_LEN];

        if (p4_level_tolerant(s))
            slice_frame(s, mapping, decided);
        else
            memcpy(decided, s->frame, sizeof(decided));
        /*endif*/
        /* §5.4.5: Sr = 0 disables spectral shaping, and the signs are then
         * §5.4.5.1's differential chain rather than the shaper's output. */
        if (mapping->shaping_redundancy == 0) {
            n = v90_demap_mapped_frame(s->cfg.law, mapping, s->bits_per_frame,
                                       &s->descramble_reg, &s->prev_sign,
                                       decided, out);
        } else {
            n = v90_demap_shaped_frame(s->cfg.law, mapping, s->bits_per_frame,
                                       &s->descramble_reg, &s->shaper, decided,
                                       out);
        }
    }
    /*endif*/
    if (n <= 0) {
        /*
         * Two very different things end up here, and conflating them sends an
         * investigation the wrong way.
         *
         * Either a codeword is not in the constellation this side asked for --
         * a digital modem that ignored CPt produces nothing but these -- or
         * every codeword *is* in the constellation but the §5.4.3 modulus
         * value needs more than K bits, which means the far end is addressing
         * more points than the K we announced can carry.  The second is not a
         * statement about any individual symbol, and it also fires for a
         * locally malformed CP: enable every Ucode and prod(Mi) is 128^6,
         * hugely over any legal K, so nearly every frame is rejected no matter
         * what arrives.  Separate them.
         */
        s->demap_failures++;
        if (mapping->shaping_redundancy == 0
            && !frame_ucodes_in_constellation(s, mapping)) {
            s->demap_out_of_constellation++;
        } else {
            s->demap_modulus_overflow++;
        }
        /*endif*/
        return 0;
    }
    /*endif*/
    if (s->stage == V90A4_RX_B1D) {
        for (int i = 0; i < n; i++) {
            if (!out[i])
                s->b1d_bit_errors++;
        }
        if (s->b1d_frames++ == 0)
            events |= V90A4_RX_EVENT_B1D;
        if (s->b1d_frames >= B1D_FRAMES) {
            /* V.90 §8.6.1 defines B1d as scrambled binary ones. §9.4.2.6
             * opens the receive path after B1d. Reject a severe startup
             * mismatch before demapping user data, using the §9.4.2
             * retrain path. The quarter-error cutoff is receiver policy. */
            if (!s->renegotiation_training && !s->control_handler
                && s->b1d_bit_errors*4 > B1D_FRAMES*s->bits_per_frame) {
                s->stage = V90A4_RX_BAD_B1D;
                return events | V90A4_RX_EVENT_BAD_B1D;
            }
            s->stage = V90A4_RX_DATA;
            events |= V90A4_RX_EVENT_DATA;
        }
        return events;
    }
    if (s->stage == V90A4_RX_DATA) {
        for (int i = 0; i < n; i++)
            queue_data_bit(s, out[i]);
        return events;
    }

    /* V.90 §8.6.5 / §9.4.1.2: the first 2040T carry known scrambled ones. */
    bool initial_trn2d = s->stage == V90A4_RX_TRN2D
        && !s->renegotiation_training && !s->control_handler
        && p4_level_tolerant(s) && s->trn2d_symbols <= TRN2D_MIN_SYMBOLS;
    if (initial_trn2d)
        s->trn2d_initial_bits += n;
    for (int i = 0; i < n; i++) {
        if (initial_trn2d)
            s->trn2d_initial_errors += !out[i];
        /* §8.6.5 is scrambled ones from the first frame, so what this counts
         * is the run before the first zero -- which is MP's start bit, and
         * therefore also where TRN2d ended. */
        if (s->stage == V90A4_RX_TRN2D  &&  !s->trn2d_broke) {
            if (out[i])
                s->trn2d_ones++;
            else
                s->trn2d_broke = true;
        }
        /*endif*/
        if (!s->control_handler)
            events |= push_bit(s, out[i]);
    }
    bool control_complete = s->control_handler
                         && s->control_handler(s->control_user, out, n);
    if (control_complete) {
        s->control_ed_armed = true;
        s->ed_zero_frames = 0;
        s->mp_seen = true;
        s->stage = V90A4_RX_MP;
    }
    /* Ed starts on a mapping-frame boundary.  Detect its two complete zero
     * frames rather than a bit run: MP's mandatory fill zeroes can precede it
     * and made the old 48-bit heuristic switch constellations mid-frame. */
    if (s->stage == V90A4_RX_MP && s->mp_seen && !control_complete
        && (!s->control_handler || s->control_ed_armed)) {
        bool all_zero = true;

        for (int i = 0; i < n; i++) {
            if (out[i]) {
                all_zero = false;
                break;
            }
        }
        /* V.92 8.8.2: Ed follows a whole acknowledged control sequence.
         * Once another nonzero frame begins, zero runs inside its body
         * cannot be Ed. A new CRC-valid completion must re-arm the gate. */
        if (s->control_handler && !all_zero) s->control_ed_armed = false;
        s->ed_zero_frames = all_zero ? s->ed_zero_frames + 1 : 0;
        if (s->ed_zero_frames >= ED_FRAMES) {
            events |= V90A4_RX_EVENT_ED;
            if (s->silence_cycle) {
                /* §9.6.2.1.6-.8: digital silence while we recondition, then
                 * Rt/R̄t under the retained training constellations. */
                s->frame_fill = 0;
                s->rd_candidate_frames = 0;
                s->rd_symbols = 0;
                s->rd_bar_symbols = 0;
                s->stage = V90A4_RX_RR_RT;
            } else {
                start_data_mapper(s);
            }
        }
    }
    return events;
}

/*
 * The receiver's decision: map each received codeword to the nearest point of
 * the constellation the mapping names, in signed linear level.
 *
 * §5.4 specifies only the transmitter's mapping; deciding which point was
 * sent is the receiver's business.  On the digital bearer every codeword IS
 * the one sent, and the exact test is right (level_tolerance 0).  Behind a
 * codec on a two-wire line -- the analogue role's normal place -- loop noise
 * requantised by the far A/D moves a level by a step or two, and an exact
 * test throws the whole six-symbol frame away: at -76 dBm0 of loop noise,
 * 2,680 of 65,536 downstream bytes in 120 s at 52000.  The sign is part of
 * the decision, so a small level the noise pushed across zero comes back.
 * Ties keep the received sign.
 */
/*
 * Behind a codec the downstream noise arrives only as whole codewords moved
 * off the grid, and TRN2d's CPt points are too far apart for that to happen
 * (docs/v92_quick_connect.md, "The analogue role behind a codec").  So count,
 * on every grid this receiver maps through, which decisions could have shown
 * a flip and which did.
 */
static void count_flips(v90_analogue_phase4_t *s, const vpcm_cp_frame_t *mapping)
{
    for (int i = 0; i < P4_FRAME_LEN; i++) {
        int c = mapping->dfi[i];
        const uint8_t *mask;
        int ur, sign, ud = -1;
        double level, best = INFINITY;

        if (c >= mapping->constellation_count)
            continue;
        mask = mapping->codec_constellations_differ ? mapping->codec_masks[c]
                                                    : mapping->masks[c];
        v90_codeword_decompose(s->cfg.law, s->frame[i], &ur, &sign);
        if (ur < 0 || ur > 127)
            continue;
        level = p4_ucode_level(s, ur);
        for (int u = 0; u < 128; u++) {
            double d;

            if (!vpcm_cp_mask_get(mask, u))
                continue;
            d = fabs(p4_ucode_level(s, u) - level);
            if (d < best) {
                best = d;
                ud = u;
            }
        }
        if (ud < 0)
            continue;
        if (ud < 127 && !vpcm_cp_mask_get(mask, ud + 1))
            s->flip_up[ud] += 1.0;
        if (ud > 0 && !vpcm_cp_mask_get(mask, ud - 1))
            s->flip_down[ud] += 1.0;
        if (ur != ud)
            s->flips++;
    }
}

static void slice_frame(v90_analogue_phase4_t *s,
                        const vpcm_cp_frame_t *mapping,
                        uint8_t out[P4_FRAME_LEN])
{
    for (int i = 0; i < P4_FRAME_LEN; i++) {
        int constellation = mapping->dfi[i];
        uint8_t received = s->frame[i];
        int level = (s->cfg.law == V90_LAW_ALAW) ? alaw_to_linear(received)
                                                 : ulaw_to_linear(received);
        int received_sign = (received & 0x80) ? 1 : 0;
        int best_distance = -1;
        uint8_t best = received;

        out[i] = received;
        if (constellation >= mapping->constellation_count)
            continue;
        /*endif*/
        for (int ucode = 0; ucode < VPCM_CP_MASK_BITS; ucode++) {
            if (!vpcm_cp_mask_get(mapping->masks[constellation], ucode))
                continue;
            /*endif*/
            for (int k = 0; k < 2; k++) {
                int sign = k ? !received_sign : received_sign;
                uint8_t cw = v90_codeword_compose(s->cfg.law, ucode, sign);
                int point = (s->cfg.law == V90_LAW_ALAW) ? alaw_to_linear(cw)
                                                         : ulaw_to_linear(cw);
                int distance = abs(point - level);

                if (best_distance < 0 || distance < best_distance) {
                    best_distance = distance;
                    best = cw;
                }
                /*endif*/
            }
            /*endfor*/
        }
        /*endfor*/
        if (best_distance >= 0) {
            out[i] = best;
            if (best != received)
                s->sliced_codewords++;
            /*endif*/
        }
        /*endif*/
    }
    /*endfor*/
}

/*
 * Is the sign history a run of §8.6.4's + + + − − − at alignment `phase`?
 * `phase` is the offset within the history at which slot 0 sits.
 */
/* §8.6.4's Ri is one level with a sign pattern on it, so compare the LEVEL.
 * Returns false when no tolerance is configured, so the caller keeps its exact
 * Ucode test -- correct on a DS0, where every codeword is the one sent. */
static bool p4_level_tolerant(const v90_analogue_phase4_t *s)
{
    return s->cfg.level_tolerance > 0.0;
}

static double p4_ucode_level(const v90_analogue_phase4_t *s, int ucode)
{
    uint8_t cw = v90_codeword_compose(s->cfg.law, ucode, 1);
    int lin = (s->cfg.law == V90_LAW_ALAW) ? alaw_to_linear(cw)
                                           : ulaw_to_linear(cw);
    return fabs((double) lin);
}

static bool p4_same_level(const v90_analogue_phase4_t *s, int a, int b)
{
    double la = p4_ucode_level(s, a);
    double lb = p4_ucode_level(s, b);

    if (lb <= 0.0)
        return a == b;
    return fabs(la - lb) <= s->cfg.level_tolerance*lb;
}

static bool r_pattern_at(const v90_analogue_phase4_t *s, int phase, int *polarity)
{
    int first;

    first = s->hist_sign[phase];
    for (int i = 0; i < R_HISTORY; i++) {
        int slot = (i - phase + R_HISTORY)%R_PERIOD;
        int want = (slot < 3) ? first : !first;

        if (s->hist_sign[i] != want)
            return false;
    }
    *polarity = first;
    return true;
}

static unsigned put_one(v90_analogue_phase4_t *s, uint8_t c)
{
    unsigned events = 0;
    int ucode;
    int sign;

    sign = codeword_sign(s, c, &ucode);

    switch (s->stage) {
    case V90A4_RX_HUNT_R:
        /*
         * Slide a window of R_HISTORY codewords along and ask whether it is
         * two whole periods of §8.6.4's pattern at one non-zero level.  Two
         * periods at a fixed magnitude is not something TRN, Ja or silence
         * produce, and §9.4.1.1 sends at least 192T of it.
         */
        memmove(s->hist_sign, s->hist_sign + 1, R_HISTORY - 1);
        memmove(s->hist_ucode, s->hist_ucode + 1,
                (R_HISTORY - 1)*sizeof(s->hist_ucode[0]));
        s->hist_sign[R_HISTORY - 1] = (uint8_t) sign;
        s->hist_ucode[R_HISTORY - 1] = ucode;
        if (s->hist_len < R_HISTORY)
            s->hist_len++;
        /*endif*/
        if (s->hist_len == R_HISTORY  &&  s->hist_ucode[0] != 0) {
            bool level = true;

            /*
             * "One non-zero level" compared in LEVEL where the codewords are
             * sliced rather than received.  Requiring twelve identical Ucodes
             * is right on a DS0 and unmeetable on a two-wire line, where the
             * recovered Ucode wanders by one: measured live on call-113805Z
             * the far end had its CPt accepted and was transmitting Ri, and
             * this reported "hunting Ri (Ri 0T)" for the whole call until the
             * §9.4.2 deadline retrained it.  Same shape as §8.4.4's Sd hunt.
             */
            /*
             * And not one level either, on a line.  §8.6.4's + + + − − − has
             * a component at 4000 Hz (amplitude a third of the level: the
             * sequence times (−1)^n sums to 2 per period of 6), and no analogue loop or
             * codec reconstruction filter passes 4000 Hz.  Take it away and
             * what remains is 2/3, 4/3, 2/3 of the level across each run of
             * three -- measured on the Apple modem's Ri
             * (reference-data/artifacts/apple-pve-20261015/v90-lt6) as Ucodes 64, 82, 68,
             * linear 527, 1151, 623 around a sent Ucode 78 (943), fixed by
             * slot for ten seconds.  Twelve symbols "at one level" therefore
             * never happen and this hunted for the whole of Phase 4 on every
             * attempt.  What an LTI channel cannot change is that the sent
             * sequence repeats every six symbols, so a slot is compared with
             * the same slot one period earlier.
             */
            if (p4_level_tolerant(s)) {
                for (int i = 0; i < R_PERIOD; i++) {
                    if (s->hist_ucode[i] == 0
                        ||  !p4_same_level(s, s->hist_ucode[i + R_PERIOD],
                                           s->hist_ucode[i])) {
                        level = false;
                        break;
                    }
                }
            } else {
                for (int i = 1; i < R_HISTORY; i++) {
                    if (s->hist_ucode[i] != s->hist_ucode[0]) {
                        level = false;
                        break;
                    }
                }
            }
            for (int phase = 0; level  &&  phase < R_PERIOD; phase++) {
                int polarity;

                if (!r_pattern_at(s, phase, &polarity))
                    continue;
                /*endif*/
                s->r_ucode = s->hist_ucode[0];
                s->r_polarity = polarity;
                /* The history's last symbol is at slot (R_HISTORY-1-phase). */
                s->r_phase = (int) ((s->index - (R_HISTORY - 1 - phase))%R_PERIOD);
                if (s->r_phase < 0)
                    s->r_phase += R_PERIOD;
                for (int i = R_PERIOD; i < R_HISTORY; i++)
                    s->r_slot_ucode[(i - phase + R_HISTORY)%R_PERIOD] = s->hist_ucode[i];
                s->r_symbols = R_HISTORY;
                s->r_level_misses = 0;
                s->r_reversed_slots = 0;
                s->stage = V90A4_RX_R;
                events |= V90A4_RX_EVENT_R;
                break;
            }
        }
        /*endif*/
        break;

    case V90A4_RX_R: {
        int slot = (int) ((s->index - s->r_phase)%R_PERIOD);
        int want;

        if (slot < 0)
            slot += R_PERIOD;
        want = (slot < 3) ? s->r_polarity : !s->r_polarity;
        s->r_symbols++;
        /*
         * Level is only asked of symbols that still read as R, and only a
         * whole period of them off level ends it.  §8.6.4's R̄ reverses every
         * sign, so its first three symbols extend R's last run to six, and on
         * a line the equalised channel's tails pull the levels on BOTH sides
         * of that run away from R's slot levels (measured -50 and +75 against
         * 67 and 64, v90-lt6 attempt 2) -- one symbol off level here threw
         * away 6194T of Ri four symbols before R̄.  The sign is what carries
         * §9.4.2.2's transition; the level only rejects a false R.
         */
        if (p4_level_tolerant(s)) {
            if (sign == want  &&  !p4_same_level(s, ucode, s->r_slot_ucode[slot]))
                s->r_level_misses++;
            else if (sign == want)
                s->r_level_misses = 0;
            /*endif*/
        }
        /*endif*/
        if (p4_level_tolerant(s) ? s->r_level_misses >= R_PERIOD
                                 : ucode != s->r_ucode) {
            /* R is over without a reversal this side could see.  §9.4.2.2 has
             * nothing to act on, so start again rather than pretend. */
            s->stage = V90A4_RX_HUNT_R;
            s->hist_len = 0;
            break;
        }
        /*endif*/
        if (sign == want) {
            /*
             * The pattern broke and then came back: that is a slipped octet
             * moving the alignment, not a reversal.  Re-acquire rather than
             * carry a wrong alignment, which would disagree on some slots for
             * the rest of the call and hide the reversal when it does come.
             */
            if (s->r_reversed_slots > 0)
                s->stage = V90A4_RX_HUNT_R, s->hist_len = 0;
            /*endif*/
            s->r_reversed_slots = 0;
            break;
        }
        /*endif*/
        /* §8.6.4: R̄ is R with every sign reversed, so a sustained run at the
         * opposite polarity is §9.4.2.2's transition -- the same shape as
         * §9.3.2.4's Sd-to-S̄d, and detected the same way. */
        if (++s->r_reversed_slots >= R_REVERSAL_SLOTS) {
            s->stage = V90A4_RX_R_BAR;
            s->r_bar_symbols = s->r_reversed_slots;
            events |= V90A4_RX_EVENT_R_BAR;
        }
        /*endif*/
        break;
    }

    case V90A4_RX_R_BAR:
        /*
         * §8.6.4 fixes R̄ at four repetitions and §9.4.1.2 sends exactly 24T of
         * it, so TRN2d's first symbol is counted rather than searched for --
         * and 24 is a whole number of frames, which is what puts the §5.4
         * frame grid in step with R's alignment.  On a DS0 a level change
         * before then means the count was wrong somewhere, so take that too.
         */
        s->r_bar_symbols++;
        /*
         * The level-change exit is the DS0's.  On a line every slot of R̄ reads
         * at its own level (see the hunt), so `ucode != r_ucode` fired on R̄'s
         * very next symbol and started TRN2d eleven symbols early -- off the
         * frame grid for the rest of the call.  There the count is the answer.
         */
        if (s->r_bar_symbols >= R_BAR_SYMBOLS
            ||  (!p4_level_tolerant(s)  &&  ucode != s->r_ucode)) {
            /* §8.6.5: scrambler, differential encoder and shaping state are
             * all zero at TRN2d's first frame, which is what makes everything
             * after it decodable. */
            start_training_mapper(s, false);
            events |= V90A4_RX_EVENT_TRN2D;
            if (s->r_bar_symbols < R_BAR_SYMBOLS) {
                /* This codeword is already TRN2d's first. */
                s->frame[s->frame_fill++] = c;
                s->trn2d_symbols++;
            }
            /*endif*/
        }
        /*endif*/
        break;

    case V90A4_RX_TRN2D:
    case V90A4_RX_MP:
    case V90A4_RX_B1D:
    case V90A4_RX_DATA:
        if (s->stage == V90A4_RX_TRN2D)
            s->trn2d_symbols++;
        /*endif*/
        s->frame[s->frame_fill++] = c;
        if (s->frame_fill == 6) {
            s->frame_fill = 0;
            events |= demap_frame(s);
        }
        /*endif*/
        break;

    case V90A4_RX_RR_RD:
    case V90A4_RX_RR_R_BAR:
    case V90A4_RX_RR_RT:
    case V90A4_RX_RR_RT_BAR:
        s->frame[s->frame_fill++] = c;
        if (s->frame_fill == 6) {
            s->frame_fill = 0;
            /* Handled below by the raw Rd tracker; no modulus demapping is
             * valid while R uses one fixed level per interval. */
            events |= demap_frame(s);
        }
        break;

    case V90A4_RX_BAD_B1D:
        break;
    }
    s->index++;
    return events;
}

unsigned v90_analogue_phase4_put(v90_analogue_phase4_t *s,
                                 const uint8_t *codewords,
                                 int count)
{
    unsigned events = 0;

    if (s == NULL  ||  codewords == NULL)
        return 0;
    for (int i = 0; i < count; i++)
        events |= put_one(s, codewords[i]);
    return events;
}

v90_analogue_phase4_rx_stage_t v90_analogue_phase4_stage(const v90_analogue_phase4_t *s)
{
    return s ? s->stage : V90A4_RX_HUNT_R;
}

const char *v90_analogue_phase4_stage_name(v90_analogue_phase4_rx_stage_t stage)
{
    switch (stage) {
    case V90A4_RX_HUNT_R: return "hunting Ri";
    case V90A4_RX_R:      return "Ri";
    case V90A4_RX_R_BAR:  return "R-bar_i";
    case V90A4_RX_TRN2D:  return "TRN2d";
    case V90A4_RX_MP:     return "MP/Ed";
    case V90A4_RX_B1D:    return "B1d";
    case V90A4_RX_DATA:   return "data";
    case V90A4_RX_RR_RD:  return "rate renegotiation Rd";
    case V90A4_RX_RR_R_BAR: return "rate renegotiation R-bar-d";
    case V90A4_RX_RR_RT:  return "rate renegotiation Rt";
    case V90A4_RX_RR_RT_BAR: return "rate renegotiation R-bar-t";
    case V90A4_RX_BAD_B1D: return "B1d validation failed";
    }
    return "?";
}

int v90_analogue_phase4_r_symbols(const v90_analogue_phase4_t *s)
{
    return s ? s->r_symbols : 0;
}

int v90_analogue_phase4_trn2d_symbols(const v90_analogue_phase4_t *s)
{
    return s ? s->trn2d_symbols : 0;
}

bool v90_analogue_phase4_initial_trn2d_errors(const v90_analogue_phase4_t *s,
                                            int *errors, int *bits)
{
    if (s == NULL || s->stage != V90A4_RX_TRN2D
        || s->trn2d_symbols < TRN2D_MIN_SYMBOLS
        || s->trn2d_initial_bits < (TRN2D_MIN_SYMBOLS/6)*s->bits_per_frame/2)
        return false;
    *errors = s->trn2d_initial_errors;
    *bits = s->trn2d_initial_bits;
    return true;
}

int v90_analogue_phase4_mp_frames(const v90_analogue_phase4_t *s)
{
    return s ? s->mp_frames : 0;
}

const v90_analogue_mp_t *v90_analogue_phase4_mp(const v90_analogue_phase4_t *s)
{
    return (s  &&  s->mp_valid) ? &s->mp : NULL;
}

int v90_analogue_phase4_demap_failures(const v90_analogue_phase4_t *s)
{
    return s ? s->demap_failures : 0;
}

int v90_analogue_phase4_demap_out_of_constellation(
        const v90_analogue_phase4_t *s)
{
    return s ? s->demap_out_of_constellation : 0;
}

int v90_analogue_phase4_demap_modulus_overflow(const v90_analogue_phase4_t *s)
{
    return s ? s->demap_modulus_overflow : 0;
}

int v90_analogue_phase4_sliced_codewords(const v90_analogue_phase4_t *s)
{
    return s ? s->sliced_codewords : 0;
}

int v90_analogue_phase4_trn2d_ones(const v90_analogue_phase4_t *s)
{
    return s ? s->trn2d_ones : 0;
}

int v90_analogue_phase4_b1d_frames(const v90_analogue_phase4_t *s)
{
    return s ? s->b1d_frames : 0;
}

int v90_analogue_phase4_b1d_bit_errors(const v90_analogue_phase4_t *s)
{
    return s ? s->b1d_bit_errors : 0;
}

int v90_analogue_phase4_rate_renegotiations(const v90_analogue_phase4_t *s)
{
    return s ? s->rate_renegotiations : 0;
}

bool v90_analogue_phase4_start_rate_renegotiation(v90_analogue_phase4_t *s,
                                                   bool silence_request)
{
    if (s == NULL || s->stage != V90A4_RX_DATA)
        return false;
    s->silence_cycle = silence_request;
    s->rd_candidate_frames = 0;
    return true;
}

bool v90_analogue_phase4_set_cp(v90_analogue_phase4_t *s,
                                const vpcm_cp_frame_t *cp)
{
    /* Only while TRN2d/MP still use CPt: B1d starts the data mapper from
     * cfg.cp, so a change after that would split the two ends. */
    if (s == NULL || cp == NULL
        || (s->stage != V90A4_RX_TRN2D && s->stage != V90A4_RX_MP)
        || v90_analogue_phase4_cp_k(cp) < 0)
        return false;
    s->cfg.cp = *cp;
    return true;
}

bool v90_analogue_phase4_set_rr_cp(v90_analogue_phase4_t *s,
                                   const vpcm_cp_frame_t *cp)
{
    if (s == NULL || cp == NULL || v90_analogue_phase4_cp_k(cp) < 0)
        return false;
    if (s->stage == V90A4_RX_DATA || s->stage == V90A4_RX_B1D) {
        /* Still demapping data with the old CP: switch when it stops. */
        s->rr_cp = *cp;
        s->rr_cp_pending = true;
    } else {
        /* R-bar-d (24T) often ends inside the block that reported Rd-to-
         * R-bar-d, so the renegotiation's TRN2d mapper may already be
         * running; nothing is demapped with CP until B1d either way. */
        s->cfg.cp = *cp;
        s->rr_cp_pending = false;
    }
    return true;
}

double v90_analogue_phase4_codec_sigma(const v90_analogue_phase4_t *s,
                                       unsigned *flips_out)
{
    if (flips_out != NULL)
        *flips_out = s ? s->flips : 0;
    if (s == NULL)
        return 0.0;
    return v90_dil_codec_flip_sigma(s->cfg.law, s->flip_up, s->flip_down,
                                    (double) s->flips, 2000.0);
}

int v90_analogue_phase4_thin_cp(vpcm_cp_frame_t *cp, v90_law_t law,
                                double sigma, double sigmas, bool codec)
{
    vpcm_cp_frame_t t;
    int removed = 0, drn;

    if (cp == NULL || !(sigma > 0.0) || !(sigmas > 0.0))
        return cp == NULL ? -1 : 0;
    t = *cp;
    for (int c = 0; c < t.constellation_count; c++) {
        int prev = -1;

        for (int u = 1; u < 128; u++) {
            double lp, lu, margin;

            if (!vpcm_cp_mask_get(t.masks[c], u))
                continue;
            lu = fabs((double) v91_codeword_to_linear(
                    law == V90_LAW_ALAW ? V91_LAW_ALAW : V91_LAW_ULAW,
                    v90_codeword_compose(law, u, 1)));
            if (prev < 0) {
                margin = lu;            /* +level against -level */
            } else if (codec) {
                margin = v90_dil_codec_pair_margin(law, prev, u);
            } else {
                lp = fabs((double) v91_codeword_to_linear(
                        law == V90_LAW_ALAW ? V91_LAW_ALAW : V91_LAW_ULAW,
                        v90_codeword_compose(law, prev, 1)));
                margin = 0.5*(lu - lp);
            }
            if (margin < sigmas*sigma) {
                vpcm_cp_mask_set(t.masks[c], u, false);
                removed++;
                continue;
            }
            prev = u;
        }
    }
    for (drn = t.drn; drn > 0; drn--) {
        t.drn = (uint8_t) drn;
        if (v90_analogue_phase4_cp_k(&t) >= 0)
            break;
    }
    if (drn < 1)
        return -1;
    *cp = t;
    return removed;
}

int v90_analogue_phase4_get_data_bits(v90_analogue_phase4_t *s,
                                      uint8_t *bits, int max_bits)
{
    int n = 0;

    if (s == NULL || bits == NULL || max_bits <= 0)
        return 0;
    while (n < max_bits && s->data_count > 0) {
        bits[n++] = s->data_bits[s->data_rd];
        s->data_rd = (s->data_rd + 1)%DATA_BIT_QUEUE;
        s->data_count--;
    }
    return n;
}

int v90_analogue_phase4_cp_k(const vpcm_cp_frame_t *cp)
{
    uint64_t product = 1;
    int d;
    int k;

    if (cp == NULL  ||  cp->drn == 0  ||  cp->shaping_redundancy > 3)
        return -1;
    /* Table 14 bit 19 picks the rate encoding, and §5.4.1 takes the sign bits
     * back out of it. */
    d = cp->drn + (cp->v90_compatibility ? 20 : 8);
    k = d - (6 - cp->shaping_redundancy);
    if (k < 1  ||  k > 56)
        return -1;
    /*
     * Table 17: Phase 4's K runs from 6 to 24, where data mode's (Table 2)
     * runs to 39.  A CPt above 24 is the one number a digital modem cannot
     * work around -- §8.6.5 maps TRN2d with it, so it has nothing to train on
     * and §9.4.1.2 never answers.
     */
    if (!cp->v90_compatibility  &&  (k < 6  ||  k > 24))
        return -1;
    for (int i = 0; i < VPCM_CP_FRAME_INTERVALS; i++) {
        int c = cp->dfi[i];
        int mi;

        if (c < 0  ||  c >= cp->constellation_count)
            return -1;
        if ((mi = vpcm_cp_mask_population(cp->masks[c])) <= 0)
            return -1;
        product *= (uint64_t) mi;
    }
    /* §5.4.3: 2^K <= prod(Mi), or the modulus encoder has more to place than
     * the constellations hold. */
    if (k < 64  &&  product < (1ULL << k))
        return -1;
    return k;
}

void v90_analogue_phase4_cap_cp(vpcm_cp_frame_t *cp, int max_drn)
{
    vpcm_cp_frame_t t;

    if (cp == NULL || max_drn <= 0 || (int) cp->drn <= max_drn)
        return;
    t = *cp;
    t.drn = (uint8_t) max_drn;
    if (v90_analogue_phase4_cp_k(&t) >= 0)
        *cp = t;
}

bool v90_analogue_phase4_build_cp(const v90_dil_measurement_t *m,
                                  v90_law_t law,
                                  double max_tx_dbm0,
                                  int shaping_redundancy,
                                  int shaping_lookahead,
                                  vpcm_cp_frame_t *cpt_out,
                                  vpcm_cp_frame_t *cp_out,
                                  double *margin_out)
{
    v90_dil_rate_plan_t plan;
    v90_dil_rate_plan_t training_plan;
    vpcm_cp_frame_t cp;
    vpcm_cp_frame_t cpt;
    int s;
    int k;

    if (m == NULL  ||  cpt_out == NULL  ||  cp_out == NULL)
        return false;
    if (shaping_redundancy < 0  ||  shaping_redundancy > 3)
        return false;
    /* §8.5.2: ld is the look-ahead requested *during spectral shaping*, so
     * with §5.4.5's shaping disabled there is nothing for it to describe. */
    if (shaping_lookahead < 0  ||  shaping_lookahead > 3
        ||
        (shaping_redundancy == 0  &&  shaping_lookahead != 0)) {
        return false;
    }
    /* The same call the engine already makes to report the rate: measured
     * noise from the bottom of the ladder, §8.5.2's Table 15 cap from the top
     * (docs/v90_constellation_selection.md).  Sr goes in here rather than onto
     * the frame afterwards because it decides the rate the plan comes back
     * with. */
    /* V.90 §8.5.2/Table 15: CP's average power must fit the maximum the
     * digital modem announced in INFO0d bits 33:37.  Passing zero here used
     * to disable the cap on every live call, producing an all-65-point CP at
     * 56 kbit/s even when the peer had explicitly offered less power. */
    /*
     * A NOISE MARGIN WITH A FLOOR.
     *
     * 3 sigma is a policy, not a requirement: §8.5.2 makes the constellation
     * the analogue modem's choice, and refusing to offer one guarantees the
     * call fails, where offering the line's best lets the digital modem
     * accept, refuse, or renegotiate later.  Measured live on call-103321Z and
     * on every other call that reached Phase 4, the DIL designs
     * Mi = 12 2 2 18 2 21, drn=1, 28000 bps with the noise ignored and NOTHING
     * at 3 sigma -- so this returned false, Phase 4 was never armed, and the
     * §9.4.2 deadline retrained the call while the digital modem sat in Ri
     * waiting for the CPt that never came.
     *
     * Both plans must come from the SAME margin or CP stops being a subset of
     * CPt (see the note below), so they back off together and the highest
     * margin at which both are complete is taken.
     *
     * CPt keeps max_tx_dbm0 = 0: it is the Phase-4 training constellation, not
     * the data-mode power offer.  Applying Table 15 to it changed the training
     * constellation itself and the Eicon fell from 0x00b2 back to Phase 3
     * before ever sending Ri (run 86).  The bounded CP is a low-level subset
     * of this set, so §8.5.2's "CP no more than 3 dB above CPt" stays
     * satisfied in the safe direction.
     *
     * The top rung is 4 sigma to each decision boundary, not 3.  At 3 sigma
     * a noise-limited CP passes B1d and then loses LAPM frames: in the
     * browser lab at -66 dBm0 of loop noise V.90 planned 48000 and moved
     * 16,187 of 65,536 downstream bytes in 120 s; at 4 sigma it planned
     * 46666 and moved 56,622.  On a line whose noise is below the G.711
     * step the measured sigma is ~0 and both rungs give the same CP.
     */
    {
        static const double ladder[] = {
            V90_DIL_TARGET_SIGMAS, 3.0, 2.0, 1.5, 1.0, 0.5, 0.0
        };
        size_t li;
        bool got = false;

        for (li = 0; li < sizeof(ladder)/sizeof(ladder[0]); li++) {
            if (v90_dil_measure_plan_rate_sr(m, 0, ladder[li], max_tx_dbm0, law,
                                             shaping_redundancy, &plan)
                &&
                v90_dil_measure_plan_rate_sr(m, 0, ladder[li], 0.0, law,
                                             shaping_redundancy, &training_plan)
                &&  plan.intervals_unprobed == 0
                &&  training_plan.intervals_unprobed == 0) {
                got = true;
                fprintf(stderr, "[V90A] 8.5.2 CP planned from the DIL: drn %u at %.1f sigma%s\n",
                        (unsigned) plan.drn, ladder[li],
                        m->codec_grid ? ", codec thresholds (levels on the G.711 grid)" : "");
                if (margin_out != NULL)
                    *margin_out = ladder[li];
                break;
            }
            /*endif*/
        }
        if (!got)
            return false;
        /*endif*/
    }

    vpcm_cp_init(&cp);
    cp.v90_compatibility = true;        /* Table 14 bit 19: 1 = CP */
    cp.drn = plan.drn;
    cp.codec_alaw = (law == V90_LAW_ALAW);
    cp.shaping_redundancy = (uint8_t) shaping_redundancy;
    cp.shaping_lookahead = (uint8_t) shaping_lookahead;
    /*
     * Table 14 bits 52:67 -- the RMS of TRN1d at the digital modem's output
     * over its RMS at the codec's D/A, unsigned Q3.13.  The measurement's
     * gain_db is the reciprocal of that ratio in dB, which is where a digital
     * pad in the path shows up, so this is the field that tells the digital
     * modem about it.
     */
    {
        double ratio = pow(10.0, -m->gain_db/20.0);
        double q = ratio*8192.0;

        if (!(q >= 0.0))
            q = 8192.0;
        if (q > 65535.0)
            q = 65535.0;
        cp.trn1d_gain_q3_13 = (uint16_t) (q + 0.5);
    }
    /* Bits 36:48 -- what this side's transmitter supports upstream.  INFO1a
     * offered 3200 baud to 31200 bit/s, so offer the same ladder and no more:
     * §9.4.2.4 picks from the intersection of this and MP's. */
    cp.upstream_rate_mask = 0x0FFF;     /* 4800 … 31200 */
    cp.constellation_count = VPCM_CP_FRAME_INTERVALS;
    cp.codec_constellations_differ = false;
    for (int i = 0; i < VPCM_CP_FRAME_INTERVALS; i++) {
        cp.dfi[i] = (uint8_t) i;
        memcpy(cp.masks[i], plan.mask[i], VPCM_CP_MASK_BYTES);
    }

    /*
     * CPt.  §8.5.2 caps CP's average power at 3 dB above CPt's.  CP uses the
     * Table-15-limited data plan above; CPt keeps the impairment/noise-only
     * training plan.  The former drops high levels from the latter, so CP is
     * on the safe side of the 3 dB relation without changing the Phase-4
     * constellation the peer trains against.  The quantity to carry across
     * for CPt's rate is K, not the
     * field -- Table 14 encodes D differently in the two ((drn + 20) against
     * (drn + 8)) while §5.4.3 and §8.6.5 are both about K.
     *
     * Table 17 then caps Phase 4's K at 24 where data mode's runs to 39, so a
     * fast line's CPt trains at a lower rate than it will carry.  That costs
     * nothing: fewer bits per frame over the same constellation is always
     * encodable, and TRN2d and MP do not need the line's full rate.
     */
    s = 6 - shaping_redundancy;
    k = training_plan.k;
    if (k > 24)
        k = 24;
    cpt = cp;
    cpt.v90_compatibility = false;      /* Table 14 bit 19: 0 = CPt */
    cpt.constellation_count = VPCM_CP_FRAME_INTERVALS;
    for (int i = 0; i < VPCM_CP_FRAME_INTERVALS; i++) {
        cpt.dfi[i] = (uint8_t) i;
        memcpy(cpt.masks[i], training_plan.mask[i], VPCM_CP_MASK_BYTES);
    }
    /*
     * §8.6.5/Table 17: TRN2d, MP and Ed are mapped with *this* CPt set, and a
     * conformant digital modem takes K from the constellation it is handed.
     * The training plan carries the full data constellation (prod(Mi) up to
     * 2^39), so a CPt that only relabels drn to K <= 24 while keeping those
     * masks is self-inconsistent: the mask capacity still says K = 31.  The
     * Eicon card builds TRN2d at the masks' capacity, not at drn -- measured
     * on reference-data/artifacts/eicon-phase4-downstream/run79: its TRN2d modulus values
     * reach 2^31.6 (K = 31) against the drn=22/K=24 we declared, so no K=24
     * receiver can demap it, and the whole call stalls in TRN2d.  Reduce the
     * set to prod(Mi) ~= 2^K by dropping the lowest-amplitude points first --
     * the noisiest, closest-spaced levels -- which also keeps CPt's average
     * power up, so §8.5.2's "CP no more than 3 dB above CPt" stays satisfied in
     * the safe direction.  (Dropping the *high* points instead -- the Table-15
     * power thinning -- is what fell the card back to Phase 3 in run 86.)
     */
    {
        int mi[VPCM_CP_FRAME_INTERVALS];
        uint64_t product = 1;

        for (int i = 0; i < VPCM_CP_FRAME_INTERVALS; i++) {
            mi[i] = vpcm_cp_mask_population(cpt.masks[i]);
            if (mi[i] <= 0)
                return false;
            product *= (uint64_t) mi[i];
        }
        for (;;) {
            int big = -1;
            uint64_t reduced;

            for (int i = 0; i < VPCM_CP_FRAME_INTERVALS; i++)
                if (mi[i] > 2  &&  (big < 0  ||  mi[i] > mi[big]))
                    big = i;
            if (big < 0)
                break;
            reduced = product / (uint64_t) mi[big] * (uint64_t) (mi[big] - 1);
            if (k < 64  &&  reduced < (1ULL << k))
                break;                 /* removing more breaks 2^K <= prod(Mi) */
            for (int u = 0; u < VPCM_CP_MASK_BITS; u++) {
                if (vpcm_cp_mask_get(cpt.masks[big], u)) {
                    vpcm_cp_mask_set(cpt.masks[big], u, false);
                    break;
                }
            }
            mi[big]--;
            product = reduced;
        }
    }
    if (k + s - 8 < 1  ||  k + s - 8 > 22)
        return false;
    cpt.drn = (uint8_t) (k + s - 8);

    if (!vpcm_cp_validate(&cp, NULL, 0)  ||  !vpcm_cp_validate(&cpt, NULL, 0))
        return false;
    /*
     * The check the digital modem is about to make.  Getting here with a frame
     * that fails it is how a Phase 4 stalls with the line looking perfect:
     * §9.4.1.2 sends R̄i only after *receiving* a CPt, and a CPt it cannot
     * build a mapper from is not one it has received.
     */
    if (v90_analogue_phase4_cp_k(&cpt) < 0  ||  v90_analogue_phase4_cp_k(&cp) < 0)
        return false;
    *cp_out = cp;
    *cpt_out = cpt;
    return true;
}

bool v90_analogue_phase4_build_zero_dil_cp(v90_law_t law,
                                           int shaping_redundancy,
                                           int shaping_lookahead,
                                           vpcm_cp_frame_t *cpt_out,
                                           vpcm_cp_frame_t *cp_out)
{
    vpcm_cp_frame_t cp;
    vpcm_cp_frame_t cpt;

    if (cpt_out == NULL || cp_out == NULL
        || shaping_redundancy < 0 || shaping_redundancy > 3
        || shaping_lookahead < 0 || shaping_lookahead > 3
        || (shaping_redundancy == 0 && shaping_lookahead != 0)) {
        return false;
    }

    /* V.90 §9.3.2.8 explicitly permits N=0. No measurement then exists, so
     * retain the minimum rate with eight widely separated levels. Ucodes
     * 1..8 were only 8 linear counts apart in mu-law: below the 32-count
     * voice-band noise measured on the direct Apple pair (2026-10-17).
     * Ucodes 32,36,...60 give at least 128 counts separation in either law;
     * every point is below Table 15's strictest 2540 amplitude limit, so
     * every mapped frame meets -16 dBm0 without assuming equal usage.
     * Their product remains 8^6 = 2^18, enough for K=15+Sr at every Sr. */
    vpcm_cp_init(&cp);
    cp.v90_compatibility = true;
    cp.drn = 1;                       /* Table 14: 28 kbit/s, minimum V.90 rate */
    cp.codec_alaw = (law == V90_LAW_ALAW);
    cp.shaping_redundancy = (uint8_t) shaping_redundancy;
    cp.shaping_lookahead = (uint8_t) shaping_lookahead;
    cp.trn1d_gain_q3_13 = 8192;       /* unity, Q3.13 */
    cp.upstream_rate_mask = 0x0FFF;   /* mandatory 4800..28800 plus 31200 */
    /* V.90 5.4.5 / V.92 5: every point carries a sign. The two mu-law
     * zero codewords collapse at the D/A, so Ucode 0 cannot carry that bit. */
    for (int ucode = 32; ucode <= 60; ucode += 4)
        vpcm_cp_mask_set(cp.masks[0], ucode, true);
    /* One field per interval, identical masks, rather than six intervals
     * sharing field 0.  8.5.2 allows sharing ("only the number of different
     * constellations need to be sent") but never asks for it, and a real
     * server pool froze in Phase 4 on CPs that shared fields while the calls
     * that reached data mode sent six (BinModem, live-1789986037).  It costs
     * 136 bits a field (Table 14's gamma). */
    cp.constellation_count = VPCM_CP_FRAME_INTERVALS;
    for (int i = 0; i < VPCM_CP_FRAME_INTERVALS; i++) {
        cp.dfi[i] = (uint8_t) i;
        memcpy(cp.masks[i], cp.masks[0], VPCM_CP_MASK_BYTES);
    }

    /* Keeping drn=4 makes D=12 and K=6+Sr, inside Table 17 for every Sr and
     * comfortably inside the same 2^18 constellation product. */
    cpt = cp;
    cpt.v90_compatibility = false;
    cpt.drn = 4;

    if (!vpcm_cp_validate(&cp, NULL, 0)
        || !vpcm_cp_validate(&cpt, NULL, 0)
        || v90_analogue_phase4_cp_k(&cp) < 0
        || v90_analogue_phase4_cp_k(&cpt) < 0) {
        return false;
    }
    *cp_out = cp;
    *cpt_out = cpt;
    return true;
}

void v90_analogue_phase4_set_control_receiver(v90_analogue_phase4_t *s,
        vpcm_training_control_handler_t handler, void *user)
{
    if (!s || s->stage != V90A4_RX_HUNT_R) return;
    s->control_handler = handler;
    s->control_user = user;
}
