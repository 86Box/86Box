/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          EMU8000 low-level 64-slot effects processor (reverb, chorus, EQ).
 *          Implemented purely from the hardware specification and CT1920
 *          Goldfinch measurements documented by florian3:
 *          https://www.fptr.net/emu8000-effects/index.html
 *          https://www.fptr.net/emu8000-effects/delay.html
 *
 *          Copyright 2026 86Box contributors.
 */
#include <stdint.h>
#include <string.h>
#ifdef _MSC_VER
#    include <intrin.h>
#endif

#include <86box/snd_emu8k_fx.h>

#define EMU8K_FX_MIN_S24 (-8388608)
#define EMU8K_FX_MAX_S24 8388607

#define FX_FLAG_READ_MEM   0x01u
#define FX_FLAG_MOVING_OFF 0x02u
#define FX_FLAG_EARLY_POP  0x04u
#define FX_FLAG_LATE_POP   0x08u

#define FX_IDLE_SCAN_FRAMES 4096u

enum {
    FX_OP_NOP = 0,
    FX_OP_G0_ADD_G8,
    FX_OP_G0_LOAD_D,
    FX_OP_G0_NEG,
    FX_OP_G0_ABS,
    FX_OP_G0_ALLPASS_SUB,
    FX_OP_G0_ALLPASS_ADD,
    FX_OP_G0_LOAD_IMM,
    FX_OP_G0_ADD_IMM,
    FX_OP_G0_SHIFT_R,
    FX_OP_G0_SHIFT_L,
    FX_OP_G0_MOV,
    FX_OP_G0_ADD,
    FX_OP_G0_SUB,
    FX_OP_G0_WRAP_ADD,
    FX_OP_G0_BUTTERFLY,
    FX_OP_G0_WAVE_COARSE,
    FX_OP_G0_WAVE_FINE,
    FX_OP_G0_DIFF_D,
    FX_OP_G0_INTERP_RF,
    FX_OP_G1_LOAD_D_G8,
    FX_OP_G2_ADD_D_G8,
    FX_OP_G3_SCALE_G8,
    FX_OP_G4_COMB_ADD,
    FX_OP_G5_COMB_SUB,
    FX_OP_G6_PAIR_ADD,
    FX_OP_G6_PAIR_SUB,
    FX_OP_G7_VEC_ADD,
    FX_OP_G7_VEC_SUB
};

/* O(1) low-nibble rounding table for G4/G8:
 * entry[k][lo] = sum_{i=0..3, (k>>i)&1} (lo >> (4 - i)). */
static const uint8_t emu8k_fx_gain4_rem[16][16] = {
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1 },
    { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1 },
    { 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3 },
    { 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3 },
    { 0, 0, 0, 0, 1, 1, 1, 1, 3, 3, 3, 3, 4, 4, 4, 4 },
    { 0, 0, 0, 0, 1, 1, 1, 1, 3, 3, 3, 3, 4, 4, 4, 4 },
    { 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7 },
    { 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7 },
    { 0, 0, 1, 1, 2, 2, 3, 3, 5, 5, 6, 6, 7, 7, 8, 8 },
    { 0, 0, 1, 1, 2, 2, 3, 3, 5, 5, 6, 6, 7, 7, 8, 8 },
    { 0, 0, 1, 1, 3, 3, 4, 4, 6, 6, 7, 7, 9, 9, 10, 10 },
    { 0, 0, 1, 1, 3, 3, 4, 4, 6, 6, 7, 7, 9, 9, 10, 10 },
    { 0, 0, 1, 1, 3, 3, 4, 4, 7, 7, 8, 8, 10, 10, 11, 11 },
    { 0, 0, 1, 1, 3, 3, 4, 4, 7, 7, 8, 8, 10, 10, 11, 11 }
};

static inline int32_t
emu8k_fx_asr32(int32_t val, int shift)
{
    return (val >= 0) ? (int32_t) ((uint32_t) val >> shift)
                      : (int32_t) (~((uint32_t) (~val) >> shift));
}

static inline int64_t
emu8k_fx_asr64(int64_t val, int shift)
{
    return (val >= 0) ? (int64_t) ((uint64_t) val >> shift)
                      : (int64_t) (~((uint64_t) (~val) >> shift));
}

int32_t
emu8k_fx_clamp24(int32_t x)
{
    if (x > EMU8K_FX_MAX_S24)
        return EMU8K_FX_MAX_S24;
    if (x < EMU8K_FX_MIN_S24)
        return EMU8K_FX_MIN_S24;
    return x;
}

int32_t
emu8k_fx_wrap24(int32_t x)
{
    const uint32_t bits = (uint32_t) x & 0xFFFFFFu;
    return (bits & 0x800000u) ? ((int32_t) bits - 0x1000000) : (int32_t) bits;
}

/* Signed 24-bit right shift H(x, j). */
static inline int32_t
emu8k_fx_shift_mag(int32_t x, int j)
{
    return (x >= 0) ? (int32_t) ((uint32_t) x >> j)
                    : -(int32_t) ((uint32_t) (~x) >> j);
}

/* O(1) exact 4-bit gain G4(x, q). */
static inline int32_t
emu8k_fx_gain4(int32_t x, uint32_t q)
{
    const uint32_t mag = (x >= 0) ? (uint32_t) x : (uint32_t) (~x);
    const uint32_t sum = (mag >> 4) * q + emu8k_fx_gain4_rem[q][mag & 15u];
    return (x >= 0) ? (int32_t) sum : -(int32_t) sum;
}

/* O(1) exact unsigned 8-bit gain accumulation on magnitude. */
static inline uint32_t
emu8k_fx_gain8_mag(uint32_t mag, uint32_t c)
{
    const uint32_t m4   = mag >> 4;
    const uint32_t c_hi = c >> 4;
    const uint32_t c_lo = c & 15u;
    return m4 * c_hi + (m4 >> 4) * c_lo +
           emu8k_fx_gain4_rem[c_hi][mag & 15u] +
           emu8k_fx_gain4_rem[c_lo][m4 & 15u];
}

/* O(1) exact 8-bit gain G8(x, c). */
static inline int32_t
emu8k_fx_gain8(int32_t x, uint32_t c)
{
    const uint32_t mag = (x >= 0) ? (uint32_t) x : (uint32_t) (~x);
    const uint32_t sum = emu8k_fx_gain8_mag(mag, c);
    return (x >= 0) ? (int32_t) sum : -(int32_t) sum;
}

/* Delay memory keeps 13 significant magnitude bits and drops at least 4 LSBs. */
static inline int32_t
emu8k_fx_quantize_delay(int32_t x)
{
    const uint32_t mag    = (x >= 0) ? (uint32_t) x : (uint32_t) (~x);
    const uint32_t padded = mag | 0x1FFFFu;
    unsigned       shift;

#if defined(__GNUC__) || defined(__clang__)
    shift = 19u - (unsigned) __builtin_clz(padded);
#elif defined(_MSC_VER)
    unsigned long msb = 0;
    _BitScanReverse(&msb, padded);
    shift = (unsigned) msb - 12u;
#else
    shift = 4u;
    while ((padded >> shift) >= (1u << 13))
        shift++;
#endif

    const uint32_t quant = mag & (~0u << shift);
    return (x >= 0) ? (int32_t) quant : (int32_t) (~quant);
}

/* O(1) parabolic chorus waveform helpers (0aCq coarse, 0aDq fine). */
static inline uint32_t
emu8k_fx_wave_param(int32_t phase)
{
    const uint32_t raw    = (uint32_t) phase;
    const uint32_t folded = (raw & 0x400000u) ? raw : ~raw;
    return folded & 0x3FFFFFu;
}

static inline int32_t
emu8k_fx_wave_coarse(int32_t phase)
{
    const uint32_t u  = emu8k_fx_wave_param(phase);
    const int32_t  hi = (int32_t) emu8k_fx_gain8_mag(u >> 5, u >> 14);
    return (phase >= 0) ? (0x20000 - hi) : (hi - 0x20000);
}

static inline int32_t
emu8k_fx_wave_fine(int32_t phase)
{
    const uint32_t u  = emu8k_fx_wave_param(phase);
    const int32_t  lo = (int32_t) emu8k_fx_gain8_mag(u >> 13, (u >> 6) & 0xFFu);
    return (phase >= 0) ? -lo : lo;
}

static void
emu8k_fx_decode_uop(emu8k_fx_uop_t *u, uint16_t offset, uint16_t word)
{
    const unsigned group = (word >> 12) & 7u;
    const unsigned a     = (word >> 8) & 15u;
    const unsigned c     = word & 0xFFu;
    const unsigned p     = (word >> 4) & 15u;
    const unsigned q     = word & 15u;
    uint8_t        flags = 0;
    uint8_t        kind  = FX_OP_NOP;

    if (word & 0x8000u)
        flags |= FX_FLAG_READ_MEM;
    if (offset <= 1u)
        flags |= FX_FLAG_MOVING_OFF;

    u->offset = offset;
    u->a      = (uint8_t) a;
    u->p      = (uint8_t) p;
    u->q      = (uint8_t) q;
    u->c      = (uint8_t) c;

    switch (group) {
        case 0:
            switch (p) {
                case 0:
                    switch (q & 3u) {
                        case 0:
                            kind = (q == 0u) ? FX_OP_NOP : FX_OP_G0_ADD_G8;
                            break;
                        case 1:
                            kind = FX_OP_G0_LOAD_D;
                            flags |= FX_FLAG_EARLY_POP;
                            break;
                        case 2:
                            kind = FX_OP_G0_NEG;
                            break;
                        default:
                            kind = FX_OP_G0_ABS;
                            break;
                    }
                    break;
                case 1:
                    kind = FX_OP_G0_ALLPASS_SUB;
                    flags |= FX_FLAG_EARLY_POP;
                    break;
                case 2:
                    kind = FX_OP_G0_ALLPASS_ADD;
                    flags |= FX_FLAG_EARLY_POP;
                    break;
                case 3:
                    kind = FX_OP_G0_LOAD_IMM;
                    break;
                case 4:
                    kind = FX_OP_G0_ADD_IMM;
                    break;
                case 5:
                    kind = FX_OP_G0_SHIFT_R;
                    u->q = (uint8_t) (q + 1u);
                    break;
                case 6:
                    kind = FX_OP_G0_SHIFT_L;
                    u->q = (uint8_t) (q & 7u);
                    break;
                case 7:
                    kind = FX_OP_G0_MOV;
                    break;
                case 8:
                    kind = FX_OP_G0_ADD;
                    break;
                case 9:
                    kind = FX_OP_G0_SUB;
                    break;
                case 10:
                    kind = FX_OP_G0_WRAP_ADD;
                    break;
                case 11:
                    kind = FX_OP_G0_BUTTERFLY;
                    break;
                case 12:
                    kind = FX_OP_G0_WAVE_COARSE;
                    break;
                case 13:
                    kind = FX_OP_G0_WAVE_FINE;
                    break;
                case 14:
                    kind = FX_OP_G0_DIFF_D;
                    flags |= (FX_FLAG_EARLY_POP | FX_FLAG_LATE_POP);
                    break;
                default:
                    kind = FX_OP_G0_INTERP_RF;
                    break;
            }
            break;

        case 1:
            kind = FX_OP_G1_LOAD_D_G8;
            flags |= FX_FLAG_EARLY_POP;
            break;

        case 2:
            kind = FX_OP_G2_ADD_D_G8;
            flags |= FX_FLAG_EARLY_POP;
            break;

        case 3:
            kind = FX_OP_G3_SCALE_G8;
            break;

        case 4:
            kind = FX_OP_G4_COMB_ADD;
            flags |= FX_FLAG_LATE_POP;
            break;

        case 5:
            kind = FX_OP_G5_COMB_SUB;
            flags |= FX_FLAG_LATE_POP;
            break;

        case 6:
            kind = (a & 1u) ? FX_OP_G6_PAIR_SUB : FX_OP_G6_PAIR_ADD;
            u->a = (uint8_t) (a & 14u);
            break;

        default: /* case 7 */
            kind = (a & 1u) ? FX_OP_G7_VEC_SUB : FX_OP_G7_VEC_ADD;
            u->a = (uint8_t) (a & 14u);
            u->q = (uint8_t) (q & 14u);
            break;
    }

    u->kind  = kind;
    u->flags = flags;
}

static uint16_t
emu8k_fx_encode_uop_word(const emu8k_fx_uop_t *u)
{
    uint16_t w = (u->flags & FX_FLAG_READ_MEM) ? 0x8000u : 0u;
    unsigned a = u->a;

    switch (u->kind) {
        case FX_OP_NOP:
        case FX_OP_G0_ADD_G8:
        case FX_OP_G0_LOAD_D:
        case FX_OP_G0_NEG:
        case FX_OP_G0_ABS:
        case FX_OP_G0_ALLPASS_SUB:
        case FX_OP_G0_ALLPASS_ADD:
        case FX_OP_G0_LOAD_IMM:
        case FX_OP_G0_ADD_IMM:
        case FX_OP_G0_SHIFT_R:
        case FX_OP_G0_SHIFT_L:
        case FX_OP_G0_MOV:
        case FX_OP_G0_ADD:
        case FX_OP_G0_SUB:
        case FX_OP_G0_WRAP_ADD:
        case FX_OP_G0_BUTTERFLY:
        case FX_OP_G0_WAVE_COARSE:
        case FX_OP_G0_WAVE_FINE:
        case FX_OP_G0_DIFF_D:
        case FX_OP_G0_INTERP_RF:
            return (uint16_t) (w | (a << 8) | u->c);
        case FX_OP_G1_LOAD_D_G8:
            return (uint16_t) (w | 0x1000u | (a << 8) | u->c);
        case FX_OP_G2_ADD_D_G8:
            return (uint16_t) (w | 0x2000u | (a << 8) | u->c);
        case FX_OP_G3_SCALE_G8:
            return (uint16_t) (w | 0x3000u | (a << 8) | u->c);
        case FX_OP_G4_COMB_ADD:
            return (uint16_t) (w | 0x4000u | (a << 8) | u->c);
        case FX_OP_G5_COMB_SUB:
            return (uint16_t) (w | 0x5000u | (a << 8) | u->c);
        case FX_OP_G6_PAIR_ADD:
            return (uint16_t) (w | 0x6000u | (a << 8) | u->c);
        case FX_OP_G6_PAIR_SUB:
            return (uint16_t) (w | 0x6000u | ((a | 1u) << 8) | u->c);
        case FX_OP_G7_VEC_ADD:
            return (uint16_t) (w | 0x7000u | (a << 8) | u->c);
        default: /* FX_OP_G7_VEC_SUB */
            return (uint16_t) (w | 0x7000u | ((a | 1u) << 8) | u->c);
    }
}

void
emu8k_fx_reset(emu8k_fx_t *fx)
{
    memset(fx, 0, sizeof(*fx));
    fx->delay_ptr   = 0xFFFFu;
    fx->delay_mask  = EMU8K_FX_RAM_MASK_16K;
    fx->ram_is_zero = 1u;
    fx->idle_dirty  = 1u;
    for (unsigned i = 0; i < EMU8K_FX_SLOTS; i++)
        emu8k_fx_decode_uop(&fx->uops[i], 0u, 0u);
}

void
emu8k_fx_set_ram_size(emu8k_fx_t *fx, int dram_k)
{
    fx->delay_mask  = (dram_k == 256) ? EMU8K_FX_RAM_MASK_64K : EMU8K_FX_RAM_MASK_16K;
    fx->ram_is_zero = 0u;
    fx->quiet_frames = 0u;
}

void
emu8k_fx_set_slot(emu8k_fx_t *fx, unsigned slot_idx, uint16_t offset, uint16_t word)
{
    if (slot_idx >= EMU8K_FX_SLOTS)
        return;

    emu8k_fx_decode_uop(&fx->uops[slot_idx], offset, word);
    fx->idle_dirty   = 1u;
    fx->idle_capable = 0u;
}

void
emu8k_fx_set_word(emu8k_fx_t *fx, unsigned init_bank, unsigned index, uint16_t val)
{
    if (init_bank >= 4u || index >= 32u)
        return;

    const unsigned slot_idx = init_bank * 16u + (index >> 1);
    emu8k_fx_uop_t *const u = &fx->uops[slot_idx];

    if (index & 1u)
        emu8k_fx_decode_uop(u, u->offset, val);
    else
        emu8k_fx_decode_uop(u, val, emu8k_fx_encode_uop_word(u));

    fx->idle_dirty   = 1u;
    fx->idle_capable = 0u;
}

void
emu8k_fx_host_write_reg(emu8k_fx_t *fx, unsigned reg_idx, uint32_t val24)
{
    if (reg_idx >= EMU8K_FX_REGS)
        return;

    const int32_t val = emu8k_fx_wrap24((int32_t) (val24 & 0xFFFFFFu));
    fx->regs[reg_idx] = val;
    if (reg_idx == 15u) {
        fx->rf_stage_prev   = val;
        fx->rf_stage_active = val;
    }
    if (reg_idx <= 8u) {
        fx->ram_is_zero  = 0u;
        fx->quiet_frames = 0u;
    }
}

void
emu8k_fx_mix_voice(int32_t bus[4], int32_t voice_sample, uint16_t cv, const uint8_t gain[4])
{
    int64_t v = emu8k_fx_asr64((int64_t) voice_sample * (int64_t) cv, 13);

    if (v > 524287)
        v = 524287;
    if (v < -524288)
        v = -524288;

    for (int ch = 0; ch < 4; ch++)
        bus[ch] = emu8k_fx_clamp24(bus[ch] + (int32_t) emu8k_fx_asr64(v * (int64_t) gain[ch], 6));
}

/* Analyze the loaded 64-slot program to determine whether silent frames
 * preserve R0..R8 == 0 and delay_ram == 0 while only advancing delay_ptr and
 * constant-increment phase accumulators in R9..RF. */
static void
emu8k_fx_analyze_idle(emu8k_fx_t *fx)
{
    uint8_t  wr_count[EMU8K_FX_REGS] = { 0 };
    uint8_t  wr_slot[EMU8K_FX_REGS]  = { 0 };
    uint16_t derived_mask            = 0;

    fx->idle_dirty       = 0u;
    fx->idle_capable     = 0u;
    fx->idle_accum_count = 0u;

    for (unsigned s = 0; s < EMU8K_FX_SLOTS; s++) {
        const emu8k_fx_uop_t *const u = &fx->uops[s];
        const unsigned              a = u->a;
        const unsigned              q = u->q;
        uint16_t                    dst_mask = 0;
        int                         writes_hi = 0;
        int                         writes_lo = 0;

        switch (u->kind) {
            case FX_OP_NOP:
                /* NOP on R9..RF still sends regs[a] into the write pipeline. */
                if (a >= 9u && !(fx->uops[(s + 2u) & 63u].flags & FX_FLAG_READ_MEM))
                    return;
                continue;
            case FX_OP_G0_LOAD_IMM:
            case FX_OP_G0_ADD_IMM:
                if (q != 0u && a <= 8u)
                    return;
                dst_mask = (uint16_t) (1u << a);
                break;
            case FX_OP_G0_WAVE_COARSE:
            case FX_OP_G0_WAVE_FINE:
                if (a <= 8u)
                    return;
                dst_mask = (uint16_t) (1u << a);
                break;
            case FX_OP_G0_ADD_G8:
            case FX_OP_G0_LOAD_D:
            case FX_OP_G0_NEG:
            case FX_OP_G0_ABS:
            case FX_OP_G0_ALLPASS_SUB:
            case FX_OP_G0_ALLPASS_ADD:
            case FX_OP_G0_SHIFT_R:
            case FX_OP_G0_SHIFT_L:
            case FX_OP_G1_LOAD_D_G8:
            case FX_OP_G2_ADD_D_G8:
            case FX_OP_G3_SCALE_G8:
            case FX_OP_G4_COMB_ADD:
            case FX_OP_G5_COMB_SUB:
                dst_mask = (uint16_t) (1u << a);
                break;
            case FX_OP_G0_MOV:
            case FX_OP_G0_ADD:
            case FX_OP_G0_SUB:
            case FX_OP_G0_WRAP_ADD:
            case FX_OP_G0_INTERP_RF:
                if (a <= 8u && q > 8u)
                    return;
                dst_mask = (uint16_t) (1u << a);
                break;
            case FX_OP_G0_BUTTERFLY:
                if ((a <= 8u && q > 8u) || (q <= 8u && a > 8u))
                    return;
                dst_mask = (uint16_t) ((1u << a) | (1u << q));
                break;
            case FX_OP_G0_DIFF_D:
                dst_mask = (uint16_t) ((1u << a) | (1u << q));
                break;
            case FX_OP_G6_PAIR_ADD:
            case FX_OP_G6_PAIR_SUB:
                if (a == 8u)
                    return;
                dst_mask = (uint16_t) (1u << a);
                break;
            default: /* G7_VEC_ADD / G7_VEC_SUB */
                if (a == 8u || (a <= 6u && q > 6u))
                    return;
                dst_mask = (uint16_t) ((1u << a) | (1u << (a + 1u)));
                break;
        }

        writes_lo = (dst_mask & 0x01FFu) != 0u;
        writes_hi = (dst_mask & 0xFE00u) != 0u;
        if (writes_lo && writes_hi)
            return;

        if (writes_hi) {
            /* High register writes must never leak into delay RAM (slot+2 must read). */
            if (!(fx->uops[(s + 2u) & 63u].flags & FX_FLAG_READ_MEM))
                return;
        }

        for (unsigned r = 9u; r < EMU8K_FX_REGS; r++) {
            if (dst_mask & (1u << r)) {
                wr_count[r]++;
                wr_slot[r] = (uint8_t) s;
            }
        }
    }

    uint16_t const_mask = 0;
    uint16_t accum_mask = 0;
    for (unsigned r = 9u; r < EMU8K_FX_REGS; r++) {
        if (wr_count[r] == 0u)
            const_mask |= (uint16_t) (1u << r);
    }

    for (unsigned r = 9u; r < EMU8K_FX_REGS; r++) {
        if (wr_count[r] == 1u) {
            const emu8k_fx_uop_t *const u = &fx->uops[wr_slot[r]];
            if (u->kind == FX_OP_G0_WRAP_ADD && u->a == r &&
                (const_mask & (1u << u->q)) && fx->idle_accum_count < 4u) {
                accum_mask |= (uint16_t) (1u << r);
                fx->idle_accum_dst[fx->idle_accum_count] = (uint8_t) r;
                fx->idle_accum_inc[fx->idle_accum_count] = u->q;
                fx->idle_accum_count++;
                continue;
            }
        }
        if (wr_count[r] != 0u)
            derived_mask |= (uint16_t) (1u << r);
    }

    /* Two-pass symbolic cleanliness simulation over execution order 63, 0..62
     * matching the two trailing catch-up frames (including the 2-stage RF tap
     * pipeline and the 2-stage writeback pipeline). */
    uint16_t clean_mask      = (uint16_t) (0x01FFu | const_mask | accum_mask);
    uint8_t  rf_active_clean = 0u;
    uint8_t  rf_prev_clean   = 0u;
    uint8_t  w_due_clean     = 0u;
    uint8_t  w_prev_clean    = 0u;
    for (int pass = 0; pass < 2; pass++) {
        for (unsigned k = 0; k < EMU8K_FX_SLOTS; k++) {
            const unsigned              s            = (k == 0u) ? 63u : (k - 1u);
            const emu8k_fx_uop_t *const u            = &fx->uops[s];
            const unsigned              a            = u->a;
            const unsigned              q            = u->q;
            const uint16_t              a_bit        = (uint16_t) (1u << a);
            const uint16_t              q_bit        = (q < 16u) ? (uint16_t) (1u << q) : 0u;
            const uint8_t               a_clean      = (uint8_t) ((clean_mask >> a) & 1u);
            const uint8_t               q_clean      = (q < 16u) ? (uint8_t) ((clean_mask >> q) & 1u) : 1u;
            const uint8_t               rf_tap_clean = rf_active_clean;
            uint8_t                     w_out_clean  = 1u;

            switch (u->kind) {
                case FX_OP_NOP:
                    w_out_clean = a_clean;
                    break;
                case FX_OP_G0_LOAD_D:
                case FX_OP_G0_LOAD_IMM:
                case FX_OP_G1_LOAD_D_G8:
                    w_out_clean = 1u;
                    if (derived_mask & a_bit)
                        clean_mask |= a_bit;
                    break;
                case FX_OP_G0_ADD_G8:
                case FX_OP_G0_NEG:
                case FX_OP_G0_ABS:
                case FX_OP_G0_ADD_IMM:
                case FX_OP_G0_SHIFT_R:
                case FX_OP_G0_SHIFT_L:
                case FX_OP_G2_ADD_D_G8:
                case FX_OP_G3_SCALE_G8:
                case FX_OP_G4_COMB_ADD:
                case FX_OP_G5_COMB_SUB:
                    w_out_clean = a_clean;
                    if (derived_mask & a_bit)
                        clean_mask = a_clean ? (uint16_t) (clean_mask | a_bit) : (uint16_t) (clean_mask & ~a_bit);
                    break;
                case FX_OP_G0_ALLPASS_SUB:
                case FX_OP_G0_ALLPASS_ADD:
                    w_out_clean = a_clean;
                    if (a == 15u)
                        rf_prev_clean = a_clean;
                    if (derived_mask & a_bit)
                        clean_mask = a_clean ? (uint16_t) (clean_mask | a_bit) : (uint16_t) (clean_mask & ~a_bit);
                    break;
                case FX_OP_G0_MOV:
                case FX_OP_G0_WAVE_COARSE:
                    w_out_clean = q_clean;
                    if (derived_mask & a_bit)
                        clean_mask = q_clean ? (uint16_t) (clean_mask | a_bit) : (uint16_t) (clean_mask & ~a_bit);
                    break;
                case FX_OP_G0_ADD:
                case FX_OP_G0_SUB:
                case FX_OP_G0_WRAP_ADD:
                case FX_OP_G0_WAVE_FINE:
                    {
                        const uint8_t ok = a_clean & q_clean;
                        w_out_clean      = ok;
                        if (derived_mask & a_bit)
                            clean_mask = ok ? (uint16_t) (clean_mask | a_bit) : (uint16_t) (clean_mask & ~a_bit);
                    }
                    break;
                case FX_OP_G0_INTERP_RF:
                    {
                        const uint8_t ok = a_clean & q_clean & rf_tap_clean;
                        w_out_clean      = ok;
                        if (derived_mask & a_bit)
                            clean_mask = ok ? (uint16_t) (clean_mask | a_bit) : (uint16_t) (clean_mask & ~a_bit);
                    }
                    break;
                case FX_OP_G0_BUTTERFLY:
                    {
                        const uint8_t ok = a_clean & q_clean;
                        w_out_clean      = ok;
                        if (q == 15u)
                            rf_prev_clean = ok;
                        if (derived_mask & q_bit)
                            clean_mask = ok ? (uint16_t) (clean_mask | q_bit) : (uint16_t) (clean_mask & ~q_bit);
                        if (derived_mask & a_bit)
                            clean_mask = ok ? (uint16_t) (clean_mask | a_bit) : (uint16_t) (clean_mask & ~a_bit);
                    }
                    break;
                case FX_OP_G0_DIFF_D:
                    w_out_clean = 1u;
                    if (q == 15u)
                        rf_prev_clean = 1u;
                    if (derived_mask & q_bit)
                        clean_mask |= q_bit;
                    if (derived_mask & a_bit)
                        clean_mask |= a_bit;
                    break;
                case FX_OP_G6_PAIR_ADD:
                case FX_OP_G6_PAIR_SUB:
                    {
                        const uint8_t ok = a_clean & (uint8_t) ((clean_mask >> (a + 1u)) & 1u);
                        w_out_clean      = ok;
                        if (derived_mask & a_bit)
                            clean_mask = ok ? (uint16_t) (clean_mask | a_bit) : (uint16_t) (clean_mask & ~a_bit);
                    }
                    break;
                default: /* G7_VEC_ADD / G7_VEC_SUB */
                    {
                        const uint16_t odd_bit = (uint16_t) (1u << (a + 1u));
                        const uint8_t  odd_ok  = (uint8_t) (((clean_mask >> (a + 1u)) & 1u) &
                                                            ((clean_mask >> (q + 1u)) & 1u));
                        const uint8_t  even_ok = a_clean & q_clean;
                        w_out_clean            = even_ok;
                        if (a + 1u == 15u)
                            rf_prev_clean = odd_ok;
                        if (derived_mask & odd_bit)
                            clean_mask = odd_ok ? (uint16_t) (clean_mask | odd_bit)
                                                : (uint16_t) (clean_mask & ~odd_bit);
                        if (derived_mask & a_bit)
                            clean_mask = even_ok ? (uint16_t) (clean_mask | a_bit)
                                                 : (uint16_t) (clean_mask & ~a_bit);
                    }
                    break;
            }

            w_due_clean     = w_prev_clean;
            w_prev_clean    = w_out_clean;
            rf_active_clean = rf_prev_clean;
            rf_prev_clean   = (uint8_t) ((clean_mask >> 15u) & 1u);
        }
    }

    if (((clean_mask & derived_mask) == derived_mask) &&
        rf_active_clean && rf_prev_clean &&
        w_due_clean && w_prev_clean)
        fx->idle_capable = 1u;
}

static inline void
emu8k_fx_exec_uop(const emu8k_fx_uop_t *const u, int32_t *const regs,
                  int32_t *const read_queue, int32_t *const delay_ram,
                  uint16_t delay_ptr, uint16_t delay_mask,
                  uint8_t *const rd_idx, uint8_t *const wr_idx,
                  int32_t *const w_prev, int32_t *const w_due,
                  int32_t *const rf_prev, int32_t *const rf_active,
                  uint16_t *const prev_writes,
                  int is_slot63, int has_late, int track_writes,
                  int late_reg, int32_t late_val)
{
    const uint8_t  flags  = u->flags;
    const int32_t  rf_tap = *rf_active;
    const uint16_t addr16 = (flags & FX_FLAG_MOVING_OFF)
                                ? (uint16_t) (((uint32_t) delay_ptr + (uint32_t) u->offset +
                                               (uint32_t) emu8k_fx_asr32(rf_tap, 8)) & 0xFFFFu)
                                : (uint16_t) (delay_ptr + u->offset);
    const uint16_t ram_addr = addr16 & delay_mask;

    int32_t d_early = read_queue[*rd_idx];
    if (flags & FX_FLAG_EARLY_POP)
        *rd_idx = (uint8_t) ((*rd_idx + 1u) & 3u);

    if (is_slot63) {
        *rd_idx = 0u;
        *wr_idx = 0u;
    }

    int32_t d_late = read_queue[*rd_idx];
    if (flags & FX_FLAG_LATE_POP)
        *rd_idx = (uint8_t) ((*rd_idx + 1u) & 3u);

    const unsigned a = u->a;
    const unsigned q = u->q;
    int32_t        write_out;

    if (track_writes)
        *prev_writes = (uint16_t) (1u << a);

    switch (u->kind) {
        case FX_OP_NOP:
            write_out = regs[a];
            break;

        case FX_OP_G0_ADD_G8:
            write_out = emu8k_fx_clamp24(regs[a] + emu8k_fx_gain8(regs[a], q));
            regs[a]   = write_out;
            break;

        case FX_OP_G0_LOAD_D:
            write_out = emu8k_fx_clamp24(d_early);
            regs[a]   = write_out;
            break;

        case FX_OP_G0_NEG:
            write_out = emu8k_fx_clamp24(-regs[a]);
            regs[a]   = write_out;
            break;

        case FX_OP_G0_ABS:
            {
                const int32_t v = regs[a];
                write_out       = emu8k_fx_clamp24((v < 0) ? -v : v);
                regs[a]         = write_out;
            }
            break;

        case FX_OP_G0_ALLPASS_SUB:
            {
                const int32_t old_ra  = regs[a];
                const int32_t new_ra  = emu8k_fx_clamp24(d_early - emu8k_fx_gain4(old_ra, q));
                const int32_t late_ra = (has_late && (int) a == late_reg) ? late_val : old_ra;
                regs[a]               = new_ra;
                if (a == 15u)
                    *rf_prev = new_ra;
                write_out = emu8k_fx_clamp24(late_ra + emu8k_fx_gain4(new_ra, q));
            }
            break;

        case FX_OP_G0_ALLPASS_ADD:
            {
                const int32_t old_ra  = regs[a];
                const int32_t new_ra  = emu8k_fx_clamp24(d_early + emu8k_fx_gain4(old_ra, q));
                const int32_t late_ra = (has_late && (int) a == late_reg) ? late_val : old_ra;
                regs[a]               = new_ra;
                if (a == 15u)
                    *rf_prev = new_ra;
                write_out = emu8k_fx_clamp24(late_ra - emu8k_fx_gain4(new_ra, q));
            }
            break;

        case FX_OP_G0_LOAD_IMM:
            write_out = emu8k_fx_wrap24((int32_t) (q << 20));
            regs[a]   = write_out;
            break;

        case FX_OP_G0_ADD_IMM:
            write_out = emu8k_fx_clamp24(regs[a] + emu8k_fx_wrap24((int32_t) (q << 20)));
            regs[a]   = write_out;
            break;

        case FX_OP_G0_SHIFT_R:
            write_out = emu8k_fx_shift_mag(regs[a], (int) q);
            regs[a]   = write_out;
            break;

        case FX_OP_G0_SHIFT_L:
            write_out = emu8k_fx_clamp24((int32_t) ((int64_t) regs[a] * (1 << q)));
            regs[a]   = write_out;
            break;

        case FX_OP_G0_MOV:
            write_out = regs[q];
            regs[a]   = write_out;
            break;

        case FX_OP_G0_ADD:
            write_out = emu8k_fx_clamp24(regs[a] + regs[q]);
            regs[a]   = write_out;
            break;

        case FX_OP_G0_SUB:
            write_out = emu8k_fx_clamp24(regs[a] - regs[q]);
            regs[a]   = write_out;
            break;

        case FX_OP_G0_WRAP_ADD:
            write_out = emu8k_fx_wrap24(regs[a] + regs[q]);
            regs[a]   = write_out;
            break;

        case FX_OP_G0_BUTTERFLY:
            {
                const int32_t old_ra  = regs[a];
                const int32_t old_rq  = regs[q];
                const int32_t diff    = emu8k_fx_clamp24(old_ra - old_rq);
                const int32_t late_ra = (has_late && (int) a == late_reg) ? late_val : old_ra;
                const int32_t late_rq = (has_late && (int) q == late_reg) ? late_val : old_rq;
                regs[q]               = diff;
                if (q == 15u)
                    *rf_prev = diff;
                write_out = emu8k_fx_clamp24(late_ra + late_rq);
                regs[a]   = write_out;
                if (track_writes)
                    *prev_writes |= (uint16_t) (1u << q);
            }
            break;

        case FX_OP_G0_WAVE_COARSE:
            write_out = emu8k_fx_wave_coarse(regs[q]);
            regs[a]   = write_out;
            break;

        case FX_OP_G0_WAVE_FINE:
            write_out = emu8k_fx_clamp24(regs[a] + emu8k_fx_wave_fine(regs[q]));
            regs[a]   = write_out;
            break;

        case FX_OP_G0_DIFF_D:
            {
                const int32_t first = emu8k_fx_clamp24(d_early);
                regs[q]             = first;
                if (q == 15u)
                    *rf_prev = first;
                write_out = emu8k_fx_clamp24(d_late - d_early);
                regs[a]   = write_out;
                if (track_writes)
                    *prev_writes |= (uint16_t) (1u << q);
            }
            break;

        case FX_OP_G0_INTERP_RF:
            write_out = emu8k_fx_clamp24(regs[a] + emu8k_fx_gain8(regs[q], (uint32_t) rf_tap & 0xFFu));
            regs[a]   = write_out;
            break;

        case FX_OP_G1_LOAD_D_G8:
            write_out = emu8k_fx_gain8(d_early, u->c);
            regs[a]   = write_out;
            break;

        case FX_OP_G2_ADD_D_G8:
            write_out = emu8k_fx_clamp24(regs[a] + emu8k_fx_gain8(d_early, u->c));
            regs[a]   = write_out;
            break;

        case FX_OP_G3_SCALE_G8:
            write_out = emu8k_fx_gain8(regs[a], u->c);
            regs[a]   = write_out;
            break;

        case FX_OP_G4_COMB_ADD:
            write_out = emu8k_fx_clamp24(emu8k_fx_gain4(regs[a], u->p) + emu8k_fx_gain4(d_late, q));
            regs[a]   = write_out;
            break;

        case FX_OP_G5_COMB_SUB:
            write_out = emu8k_fx_clamp24(emu8k_fx_gain4(regs[a], u->p) - emu8k_fx_gain4(d_late, q));
            regs[a]   = write_out;
            break;

        case FX_OP_G6_PAIR_ADD:
            write_out = emu8k_fx_clamp24(regs[a] + emu8k_fx_gain8(regs[a + 1u], u->c));
            regs[a]   = write_out;
            break;

        case FX_OP_G6_PAIR_SUB:
            write_out = emu8k_fx_clamp24(regs[a] - emu8k_fx_gain8(regs[a + 1u], u->c));
            regs[a]   = write_out;
            break;

        case FX_OP_G7_VEC_ADD:
            {
                const int32_t old_dst = regs[a];
                const int32_t old_src = regs[q];
                const int32_t odd_res = emu8k_fx_clamp24(regs[a + 1u] + emu8k_fx_gain4(regs[q + 1u], u->p));
                const int32_t l_dst   = (has_late && (int) a == late_reg) ? late_val : old_dst;
                const int32_t l_src   = (has_late && (int) q == late_reg) ? late_val : old_src;
                regs[a + 1u]          = odd_res;
                if (a + 1u == 15u)
                    *rf_prev = odd_res;
                write_out = emu8k_fx_clamp24(l_dst + emu8k_fx_gain4(l_src, u->p));
                regs[a]   = write_out;
                if (track_writes)
                    *prev_writes |= (uint16_t) (1u << (a + 1u));
            }
            break;

        default: /* FX_OP_G7_VEC_SUB */
            {
                const int32_t old_dst = regs[a];
                const int32_t old_src = regs[q];
                const int32_t odd_res = emu8k_fx_clamp24(regs[a + 1u] - emu8k_fx_gain4(regs[q + 1u], u->p));
                const int32_t l_dst   = (has_late && (int) a == late_reg) ? late_val : old_dst;
                const int32_t l_src   = (has_late && (int) q == late_reg) ? late_val : old_src;
                regs[a + 1u]          = odd_res;
                if (a + 1u == 15u)
                    *rf_prev = odd_res;
                write_out = emu8k_fx_clamp24(l_dst - emu8k_fx_gain4(l_src, u->p));
                regs[a]   = write_out;
                if (track_writes)
                    *prev_writes |= (uint16_t) (1u << (a + 1u));
            }
            break;
    }

    if (flags & FX_FLAG_READ_MEM) {
        read_queue[*wr_idx] = delay_ram[ram_addr];
        *wr_idx             = (uint8_t) ((*wr_idx + 1u) & 3u);
    } else {
        delay_ram[ram_addr] = emu8k_fx_quantize_delay(*w_due);
    }

    *w_due     = *w_prev;
    *w_prev    = write_out;
    *rf_active = *rf_prev;
    *rf_prev   = regs[15];
}

void
emu8k_fx_step_slot(emu8k_fx_t *fx, unsigned slot_idx, const int32_t bus[4], int32_t next_reverb)
{
    if (slot_idx == 63u || (slot_idx >= 1u && slot_idx <= 3u)) {
        const unsigned bus_reg = (slot_idx == 63u) ? 0u : slot_idx;
        if (!(fx->prev_writes & (uint16_t) (1u << bus_reg)))
            fx->regs[bus_reg] = bus[bus_reg];
    }

    const int     late_reg = (slot_idx == 62u) ? 0 : ((slot_idx < 3u) ? (int) (slot_idx + 1u) : -1);
    const int32_t late_val = (late_reg == 0) ? next_reverb : ((late_reg > 0) ? bus[late_reg] : 0);
    uint16_t      ptr      = fx->delay_ptr;

    emu8k_fx_exec_uop(&fx->uops[slot_idx], fx->regs, fx->read_queue, fx->delay_ram,
                      ptr, fx->delay_mask, &fx->read_rd_idx, &fx->read_wr_idx,
                      &fx->write_stage_prev, &fx->write_stage_due,
                      &fx->rf_stage_prev, &fx->rf_stage_active,
                      &fx->prev_writes,
                      slot_idx == 63u, late_reg >= 0, 1, late_reg, late_val);

    if (slot_idx == 63u)
        fx->delay_ptr = (uint16_t) ((ptr + 1u) & 0xFFFFu);

    fx->ram_is_zero  = 0u;
    fx->quiet_frames = 0u;
}

static inline void
emu8k_fx_run_frame_fast(const emu8k_fx_uop_t *const uops, int32_t *const regs,
                        int32_t *const read_queue, int32_t *const delay_ram,
                        uint16_t *const delay_ptr, uint16_t delay_mask,
                        uint8_t *const rd_idx, uint8_t *const wr_idx,
                        int32_t *const w_prev, int32_t *const w_due,
                        int32_t *const rf_prev, int32_t *const rf_active,
                        uint16_t *const prev_writes,
                        const int32_t bus[4], int32_t next_reverb,
                        int32_t *out_l, int32_t *out_r)
{
    uint16_t ptr = *delay_ptr;

    /* Slot 63: bus load R0, pointer advance, FIFO reset. */
    if (!(*prev_writes & 1u))
        regs[0] = bus[0];
    emu8k_fx_exec_uop(&uops[63], regs, read_queue, delay_ram,
                      ptr, delay_mask, rd_idx, wr_idx,
                      w_prev, w_due, rf_prev, rf_active, prev_writes,
                      1, 0, 0, -1, 0);
    ptr = (uint16_t) ((ptr + 1u) & 0xFFFFu);

    /* Slots 0, 1, 2: late bus lookahead and bus loads R1..R3. */
    emu8k_fx_exec_uop(&uops[0], regs, read_queue, delay_ram,
                      ptr, delay_mask, rd_idx, wr_idx,
                      w_prev, w_due, rf_prev, rf_active, prev_writes,
                      0, 1, 1, 1, bus[1]);

    if (!(*prev_writes & 2u))
        regs[1] = bus[1];
    emu8k_fx_exec_uop(&uops[1], regs, read_queue, delay_ram,
                      ptr, delay_mask, rd_idx, wr_idx,
                      w_prev, w_due, rf_prev, rf_active, prev_writes,
                      0, 1, 1, 2, bus[2]);

    if (!(*prev_writes & 4u))
        regs[2] = bus[2];
    emu8k_fx_exec_uop(&uops[2], regs, read_queue, delay_ram,
                      ptr, delay_mask, rd_idx, wr_idx,
                      w_prev, w_due, rf_prev, rf_active, prev_writes,
                      0, 1, 1, 3, bus[3]);

    if (!(*prev_writes & 8u))
        regs[3] = bus[3];
    emu8k_fx_exec_uop(&uops[3], regs, read_queue, delay_ram,
                      ptr, delay_mask, rd_idx, wr_idx,
                      w_prev, w_due, rf_prev, rf_active, prev_writes,
                      0, 0, 0, -1, 0);

    /* Slots 4..59: no bus loads, no late operands, no write-mask tracking. */
    for (unsigned s = 4u; s <= 59u; s++) {
        emu8k_fx_exec_uop(&uops[s], regs, read_queue, delay_ram,
                          ptr, delay_mask, rd_idx, wr_idx,
                          w_prev, w_due, rf_prev, rf_active, prev_writes,
                          0, 0, 0, -1, 0);
    }
    *out_l = emu8k_fx_asr32(regs[2], 8);

    /* Slots 60, 61. */
    emu8k_fx_exec_uop(&uops[60], regs, read_queue, delay_ram,
                      ptr, delay_mask, rd_idx, wr_idx,
                      w_prev, w_due, rf_prev, rf_active, prev_writes,
                      0, 0, 0, -1, 0);
    emu8k_fx_exec_uop(&uops[61], regs, read_queue, delay_ram,
                      ptr, delay_mask, rd_idx, wr_idx,
                      w_prev, w_due, rf_prev, rf_active, prev_writes,
                      0, 0, 0, -1, 0);

    /* Slot 62: late lookahead to next frame's R0, write-mask tracked for slot 63. */
    emu8k_fx_exec_uop(&uops[62], regs, read_queue, delay_ram,
                      ptr, delay_mask, rd_idx, wr_idx,
                      w_prev, w_due, rf_prev, rf_active, prev_writes,
                      0, 1, 1, 0, next_reverb);
    *out_r = emu8k_fx_asr32(regs[3], 8);

    *delay_ptr = ptr;
}

void
emu8k_fx_process_frame(emu8k_fx_t *fx, const int32_t bus[4], int32_t next_reverb,
                       int32_t *out_l, int32_t *out_r)
{
    emu8k_fx_run_frame_fast(fx->uops, fx->regs, fx->read_queue, fx->delay_ram,
                            &fx->delay_ptr, fx->delay_mask, &fx->read_rd_idx, &fx->read_wr_idx,
                            &fx->write_stage_prev, &fx->write_stage_due,
                            &fx->rf_stage_prev, &fx->rf_stage_active, &fx->prev_writes,
                            bus, next_reverb, out_l, out_r);
    fx->ram_is_zero  = 0u;
    fx->quiet_frames = 0u;
}

static inline int
emu8k_fx_audio_state_zero(const emu8k_fx_t *fx)
{
    int32_t acc = fx->write_stage_prev | fx->write_stage_due |
                  fx->read_queue[0] | fx->read_queue[1] |
                  fx->read_queue[2] | fx->read_queue[3];
    for (unsigned r = 0; r <= 8u; r++)
        acc |= fx->regs[r];
    return acc == 0;
}

static int
emu8k_fx_scan_ram_zero(const emu8k_fx_t *fx)
{
    const uint32_t count = (uint32_t) fx->delay_mask + 1u;
    for (uint32_t i = 0; i < count; i++) {
        if (fx->delay_ram[i] != 0)
            return 0;
    }
    return 1;
}

void
emu8k_fx_process_block(emu8k_fx_t *fx, const int32_t (*bus)[4], int32_t prev_bus[4],
                       int32_t *out_stereo, int count, int unmuted)
{
    if (count <= 0)
        return;

    if (fx->idle_dirty)
        emu8k_fx_analyze_idle(fx);

    int32_t bus_any = prev_bus[0] | prev_bus[1] | prev_bus[2] | prev_bus[3];
    for (int n = 0; n < count && !bus_any; n++)
        bus_any |= bus[n][0] | bus[n][1] | bus[n][2] | bus[n][3];

    const int audio_zero = emu8k_fx_audio_state_zero(fx);

    if (!bus_any && fx->idle_capable && fx->ram_is_zero && audio_zero) {
        if (out_stereo != NULL)
            memset(out_stereo, 0, (size_t) count * 2u * sizeof(int32_t));

        const int32_t zero_bus[4] = { 0, 0, 0, 0 };
        int           tail        = count;
        if (count >= 3) {
            const uint32_t skip = (uint32_t) (count - 2);
            fx->delay_ptr       = (uint16_t) (((uint32_t) fx->delay_ptr + skip) & 0xFFFFu);
            for (unsigned k = 0; k < fx->idle_accum_count; k++) {
                const unsigned dst      = fx->idle_accum_dst[k];
                const unsigned inc      = fx->idle_accum_inc[k];
                const uint32_t next_val = (uint32_t) fx->regs[dst] +
                                          (uint32_t) fx->regs[inc] * skip;
                fx->regs[dst]           = emu8k_fx_wrap24((int32_t) (next_val & 0xFFFFFFu));
            }
            tail = 2;
        }

        for (int n = 0; n < tail; n++) {
            int32_t dummy_l = 0;
            int32_t dummy_r = 0;
            emu8k_fx_run_frame_fast(fx->uops, fx->regs, fx->read_queue, fx->delay_ram,
                                    &fx->delay_ptr, fx->delay_mask, &fx->read_rd_idx, &fx->read_wr_idx,
                                    &fx->write_stage_prev, &fx->write_stage_due,
                                    &fx->rf_stage_prev, &fx->rf_stage_active, &fx->prev_writes,
                                    zero_bus, 0, &dummy_l, &dummy_r);
        }
        return;
    }

    fx->ram_is_zero = 0u;
    if (bus_any || !audio_zero)
        fx->quiet_frames = 0u;

    uint16_t ptr         = fx->delay_ptr;
    uint16_t delay_mask  = fx->delay_mask;
    uint8_t  rd_idx      = fx->read_rd_idx;
    uint8_t  wr_idx      = fx->read_wr_idx;
    int32_t  w_prev      = fx->write_stage_prev;
    int32_t  w_due       = fx->write_stage_due;
    int32_t  rf_prev     = fx->rf_stage_prev;
    int32_t  rf_active   = fx->rf_stage_active;
    uint16_t prev_writes = fx->prev_writes;
    int32_t  pb[4]       = { prev_bus[0], prev_bus[1], prev_bus[2], prev_bus[3] };

    for (int n = 0; n < count; n++) {
        int32_t out_l = 0;
        int32_t out_r = 0;
        emu8k_fx_run_frame_fast(fx->uops, fx->regs, fx->read_queue, fx->delay_ram,
                                &ptr, delay_mask, &rd_idx, &wr_idx,
                                &w_prev, &w_due, &rf_prev, &rf_active, &prev_writes,
                                pb, bus[n][0], &out_l, &out_r);
        pb[0] = bus[n][0];
        pb[1] = bus[n][1];
        pb[2] = bus[n][2];
        pb[3] = bus[n][3];

        if (out_stereo != NULL) {
            if (unmuted) {
                out_stereo[n * 2]     = out_l;
                out_stereo[n * 2 + 1] = out_r;
            } else {
                out_stereo[n * 2]     = 0;
                out_stereo[n * 2 + 1] = 0;
            }
        }
    }

    fx->delay_ptr        = ptr;
    fx->read_rd_idx      = rd_idx;
    fx->read_wr_idx      = wr_idx;
    fx->write_stage_prev = w_prev;
    fx->write_stage_due  = w_due;
    fx->rf_stage_prev    = rf_prev;
    fx->rf_stage_active  = rf_active;
    fx->prev_writes      = prev_writes;
    memcpy(prev_bus, pb, sizeof(pb));

    if (!bus_any && fx->idle_capable && !fx->ram_is_zero && emu8k_fx_audio_state_zero(fx)) {
        fx->quiet_frames += (uint32_t) count;
        if (fx->quiet_frames >= FX_IDLE_SCAN_FRAMES) {
            if (emu8k_fx_scan_ram_zero(fx))
                fx->ram_is_zero = 1u;
            else
                fx->quiet_frames = 0u;
        }
    } else if (!bus_any) {
        fx->quiet_frames = 0u;
    }
}

void
emu8k_fx_load_default_program(emu8k_fx_t *fx, uint16_t init1[32], uint16_t init2[32],
                              uint16_t init3[32], uint16_t init4[32])
{
    /* Creative EMU8000 Programming Guide default effects program. */
    static const uint16_t def_init1[32] = {
        0x0C10, 0x8470, 0x14FE, 0xB488, 0x167F, 0xA470, 0x18E7, 0x84B5,
        0x1B6E, 0x842A, 0x1F1D, 0x852A, 0x0DA3, 0x0F7C, 0x167E, 0x7254,
        0x0000, 0x842A, 0x0001, 0x852A, 0x18E6, 0x0BAA, 0x1B6D, 0x7234,
        0x229F, 0x8429, 0x2746, 0x8529, 0x1F1C, 0x06E7, 0x229E, 0x7224,
    };
    static const uint16_t def_init2[32] = {
        0x0DA4, 0x8429, 0x2C29, 0x8529, 0x2745, 0x07F6, 0x2C28, 0x7254,
        0x383B, 0x8428, 0x320F, 0x8528, 0x320E, 0x0F02, 0x1341, 0x7264,
        0x3EB6, 0x8428, 0x3EB9, 0x8528, 0x383A, 0x0FA9, 0x3EB5, 0x7294,
        0x3EB7, 0x8474, 0x3EBA, 0x8575, 0x3EB8, 0x44C3, 0x3EBB, 0x45C3,
    };
    static const uint16_t def_init3[32] = {
        0x0000, 0xA404, 0x0001, 0xA504, 0x141F, 0x0671, 0x14FD, 0x0287,
        0x3EBC, 0xE610, 0x3EC8, 0x0C7B, 0x031A, 0x07E6, 0x3EC8, 0x86F7,
        0x3EC0, 0x821E, 0x3EBE, 0xD208, 0x3EBD, 0x021F, 0x3ECA, 0x0386,
        0x3EC1, 0x0C03, 0x3EC9, 0x031E, 0x3ECA, 0x8C4C, 0x3EBF, 0x0C55,
    };
    static const uint16_t def_init4[32] = {
        0x3EC9, 0xC208, 0x3EC4, 0xBC84, 0x3EC8, 0x0EAD, 0x3EC8, 0xD308,
        0x3EC2, 0x8F7E, 0x3ECB, 0x021E, 0x3ECB, 0xD208, 0x3EC5, 0x031F,
        0x3EC6, 0xC308, 0x3EC3, 0x32FF, 0x3EC9, 0x0265, 0x3EC9, 0x831E,
        0x1342, 0xD308, 0x3EC7, 0x33FF, 0x0000, 0x8365, 0x1420, 0x9570,
    };

    for (unsigned i = 0; i < 32u; i++) {
        if (init1)
            init1[i] = def_init1[i];
        if (init2)
            init2[i] = def_init2[i];
        if (init3)
            init3[i] = def_init3[i];
        if (init4)
            init4[i] = def_init4[i];
        emu8k_fx_set_word(fx, 0u, i, def_init1[i]);
        emu8k_fx_set_word(fx, 1u, i, def_init2[i]);
        emu8k_fx_set_word(fx, 2u, i, def_init3[i]);
        emu8k_fx_set_word(fx, 3u, i, def_init4[i]);
    }

    emu8k_fx_host_write_reg(fx, 9u, 0);
    emu8k_fx_host_write_reg(fx, 10u, 0x000083u);
    emu8k_fx_host_write_reg(fx, 13u, 0x008000u);
    emu8k_fx_host_write_reg(fx, 14u, 0);
}
