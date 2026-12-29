/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          EMU8000 low-level 64-slot effects processor (reverb, chorus, EQ).
 *          Implements the exact 24-bit integer instruction set, delay RAM
 *          addressing/quantization, read FIFO, write pipeline, and RF tap
 *          timing documented and hardware-verified on a CT1920 Goldfinch by
 *          florian3:
 *          https://www.fptr.net/emu8000-effects/index.html
 *
 *          Copyright 2026 86Box contributors.
 */
#include <stdint.h>
#include <string.h>

#include <86box/snd_emu8k_fx.h>

static inline int32_t
emu8k_fx_asr32(int32_t x, int shift)
{
    return (x >= 0) ? (int32_t) ((uint32_t) x >> shift)
                    : (int32_t) (~((uint32_t) (~x) >> shift));
}

static inline int64_t
emu8k_fx_asr64(int64_t x, int shift)
{
    return (x >= 0) ? (int64_t) ((uint64_t) x >> shift)
                    : (int64_t) (~((uint64_t) (~x) >> shift));
}

int32_t
emu8k_fx_sat(int32_t x)
{
    if (x > 8388607)
        return 8388607;
    if (x < -8388608)
        return -8388608;
    return x;
}

int32_t
emu8k_fx_wrap(int32_t x)
{
    const uint32_t u = (uint32_t) x & 0xFFFFFFu;
    return (u & 0x800000u) ? (int32_t) (u | 0xFF000000u) : (int32_t) u;
}

int32_t
emu8k_fx_gain(int32_t x, uint32_t c, int b)
{
    if (c == 0)
        return 0;

    const uint32_t mag = (x < 0) ? (uint32_t) (~x) : (uint32_t) x;
    uint32_t       sum = 0;

    for (int shift = b; c != 0; c >>= 1, shift--) {
        if (c & 1u)
            sum += mag >> shift;
    }

    return (x < 0) ? -(int32_t) sum : (int32_t) sum;
}

int32_t
emu8k_fx_delay_encode(int32_t x)
{
    const uint32_t mag = (x < 0) ? (uint32_t) (~x) : (uint32_t) x;
    int            shift = 4;

    while ((mag >> shift) >= (1u << 13))
        shift++;

    const uint32_t val = (mag >> shift) << shift;
    return (x < 0) ? (int32_t) (~val) : (int32_t) val;
}

static int
emu8k_fx_read_count(uint16_t w)
{
    const unsigned g = (w >> 12) & 7u;
    const unsigned p = (w >> 4) & 15u;

    if (g != 0)
        return (g == 1u || g == 2u || g == 4u || g == 5u) ? 1 : 0;
    if (p == 14u)
        return 2;
    return (p == 1u || p == 2u || (w & 0xF3u) == 1u) ? 1 : 0;
}

void
emu8k_fx_reset(emu8k_fx_t *fx)
{
    memset(fx, 0, sizeof(*fx));
    fx->n        = 0xFFFFu;
    fx->ram_mask = EMU8K_FX_RAM_MASK_16K;
}

void
emu8k_fx_set_ram_size(emu8k_fx_t *fx, int dram_k)
{
    fx->ram_mask = (dram_k == 256) ? EMU8K_FX_RAM_MASK_64K : EMU8K_FX_RAM_MASK_16K;
}

void
emu8k_fx_set_word(emu8k_fx_t *fx, unsigned init_bank, unsigned index, uint16_t val)
{
    if (init_bank >= 4u || index >= 32u)
        return;

    const unsigned slot = init_bank * 16u + (index >> 1);
    if (index & 1u)
        fx->op[slot] = val;
    else
        fx->off[slot] = val;
}

void
emu8k_fx_mix_voice(int32_t bus[4], int32_t sample, uint16_t cv, const uint8_t gain[4])
{
    int64_t v = emu8k_fx_asr64((int64_t) sample * (int64_t) cv, 13);

    if (v > 524287)
        v = 524287;
    if (v < -524288)
        v = -524288;

    for (int i = 0; i < 4; i++)
        bus[i] = emu8k_fx_sat(bus[i] + (int32_t) emu8k_fx_asr64(v * (int64_t) gain[i], 6));
}

static int32_t
emu8k_fx_alu(emu8k_fx_t *fx, uint16_t w, int32_t d, int32_t e, int32_t tap,
             int late, int32_t incoming, int other_tap)
{
    int32_t *const r = fx->r;
    const unsigned g = (w >> 12) & 7u;
    const unsigned a = (w >> 8) & 15u;
    const uint32_t c = w & 0xFFu;
    const uint32_t p = c >> 4;
    const uint32_t q = c & 15u;
    const unsigned h = a & 14u;
    const unsigned j = q & 14u;
    const int32_t  s = (a & 1u) ? -1 : 1;
    const int32_t  x = r[a];
    const int32_t  b = r[q];

    unsigned dst       = a;
    int      side      = -1;
    int32_t  primary   = x;
    int32_t  secondary = 0;
    int32_t  store     = 0;
    int      has_store = 0;

    switch (g) {
        case 1:
            primary = emu8k_fx_gain(d, c, 8);
            break;
        case 2:
            primary += emu8k_fx_gain(d, c, 8);
            break;
        case 3:
            primary = emu8k_fx_gain(x, c, 8);
            break;
        case 4:
            primary = emu8k_fx_gain(x, p, 4) + emu8k_fx_gain(d, q, 4);
            break;
        case 5:
            primary = emu8k_fx_gain(x, p, 4) - emu8k_fx_gain(d, q, 4);
            break;
        case 6:
            dst     = h;
            primary = r[h] + s * emu8k_fx_gain(r[h + 1], c, 8);
            break;
        case 7:
            dst       = h;
            side      = (int) (h + 1u);
            primary   = ((int) h == late ? incoming : r[h]) + s * emu8k_fx_gain((int) j == late ? incoming : r[j], p, 4);
            secondary = r[h + 1] + s * emu8k_fx_gain(r[j + 1], p, 4);
            break;
        default:
            switch (p) {
                case 0:
                    switch (q & 3u) {
                        case 0:
                            primary += emu8k_fx_gain(x, q, 8);
                            break;
                        case 1:
                            primary = d;
                            break;
                        case 2:
                            primary = -x;
                            break;
                        default:
                            primary = (x < 0) ? -x : x;
                            break;
                    }
                    break;
                case 1:
                case 2:
                    {
                        const int32_t k = (p == 1u) ? 1 : -1;
                        primary         = emu8k_fx_sat(d - k * emu8k_fx_gain(x, q, 4));
                        store           = emu8k_fx_sat(((int) a == late ? incoming : x) + k * emu8k_fx_gain(primary, q, 4));
                        has_store       = 1;
                    }
                    break;
                case 3:
                    primary = emu8k_fx_wrap((int32_t) (q << 20));
                    break;
                case 4:
                    primary += emu8k_fx_wrap((int32_t) (q << 20));
                    break;
                case 5:
                    primary = emu8k_fx_gain(x, 1u, (int) q + 1);
                    break;
                case 6:
                    primary = (int32_t) ((int64_t) x * (1 << (q & 7u)));
                    break;
                case 7:
                    primary = b;
                    break;
                case 8:
                    primary += b;
                    break;
                case 9:
                    primary -= b;
                    break;
                case 10:
                    primary = emu8k_fx_wrap(x + b);
                    break;
                case 11:
                    side      = (int) q;
                    secondary = x - b;
                    primary   = ((int) a == late ? incoming : x) + ((int) q == late ? incoming : b);
                    break;
                case 12:
                case 13:
                    {
                        const uint32_t u   = ((uint32_t) b & 0x400000u) ? (uint32_t) b : ~(uint32_t) b;
                        const int32_t  f   = (int32_t) (u & 0x3FFFFFu);
                        const int32_t  pol = (b < 0) ? -1 : 1;
                        if (p == 12u)
                            primary = pol * (131072 - emu8k_fx_gain(f, (uint32_t) f >> 14, 13));
                        else
                            primary -= pol * emu8k_fx_gain(f, ((uint32_t) f >> 6) & 0xFFu, 21);
                    }
                    break;
                case 14:
                    primary   = e - d;
                    side      = (int) q;
                    secondary = d;
                    break;
                case 15:
                    primary += emu8k_fx_gain(b, (uint32_t) tap & 0xFFu, 8);
                    break;
            }
            break;
    }

    fx->last = (uint16_t) (1u << dst);
    if (side >= 0) {
        fx->last |= (uint16_t) (1u << side);
        r[side] = emu8k_fx_sat(secondary);
        if (side == 15)
            fx->tap[other_tap] = r[15];
    }
    r[dst] = emu8k_fx_sat(primary);
    if (has_store && dst == 15u)
        fx->tap[other_tap] = r[15];

    return has_store ? store : r[dst];
}

void
emu8k_fx_slot(emu8k_fx_t *fx, int i, const int32_t bus[4], int32_t next0)
{
    int32_t *const r = fx->r;

    if (i == 63 || (i >= 1 && i <= 3)) {
        const int j = (i == 63) ? 0 : i;
        if (!(fx->last & (uint16_t) (1u << j)))
            r[j] = bus[j];
    }

    const uint16_t off     = fx->off[i];
    const uint16_t w       = fx->op[i];
    const int32_t  rf      = fx->tap[i & 1];
    const int32_t  rf_off  = (off < 2u) ? emu8k_fx_asr32(rf, 8) : 0;
    const uint16_t address = (uint16_t) (((uint32_t) fx->n + (uint32_t) off + (uint32_t) rf_off) & 0xFFFFu);
    const uint16_t at      = address & fx->ram_mask;

    const int     late     = (i == 62) ? 0 : (i < 3 ? i + 1 : -1);
    const int32_t incoming = (late == 0) ? next0 : (late >= 1 ? bus[late] : 0);

    const unsigned g     = (w >> 12) & 7u;
    const int      nread = emu8k_fx_read_count(w);
    const int      later = (g == 4u || g == 5u);

    int32_t d = fx->buf[fx->head];
    if (nread && !later)
        fx->head = (uint8_t) ((fx->head + 1u) & 3u);
    if (i == 63) {
        fx->n    = (uint16_t) ((fx->n + 1u) & 0xFFFFu);
        fx->head = 0;
        fx->tail = 0;
    }
    const int32_t e = fx->buf[fx->head];
    if (nread == 2 || later)
        fx->head = (uint8_t) ((fx->head + 1u) & 3u);
    if (later)
        d = e;

    const int32_t W       = emu8k_fx_alu(fx, w, d, e, rf, late, incoming, 1 - (i & 1));
    const int32_t pending = fx->pipe[i & 1];

    if (w & 0x8000u) {
        fx->buf[fx->tail] = fx->ram[at];
        fx->tail          = (uint8_t) ((fx->tail + 1u) & 3u);
    } else {
        fx->ram[at] = emu8k_fx_delay_encode(pending);
    }

    fx->pipe[i & 1] = W;
    fx->tap[i & 1]  = r[15];
}

void
emu8k_fx_frame(emu8k_fx_t *fx, const int32_t bus[4], int32_t next0,
               int32_t *out_l, int32_t *out_r)
{
    int32_t left = 0;

    emu8k_fx_slot(fx, 63, bus, next0);
    for (int i = 0; i <= 62; i++) {
        emu8k_fx_slot(fx, i, bus, next0);
        if (i == 59)
            left = emu8k_fx_asr32(fx->r[2], 8);
    }

    *out_l = left;
    *out_r = emu8k_fx_asr32(fx->r[3], 8);
}

void
emu8k_fx_load_default_program(emu8k_fx_t *fx, uint16_t init1[32], uint16_t init2[32],
                              uint16_t init3[32], uint16_t init4[32])
{
    /* Creative EMU8000 Programming Guide default effects program ("guide"). */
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

    fx->r[9]  = 0;
    fx->r[10] = 0x000083;
    fx->r[13] = 0x008000;
    fx->r[14] = 0;
}
